/**
 * @file src/aurora_session_safety.h
 * @brief Host-side settings that survive transport replacement until Aurora ends remote control.
 */
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

#include "audio.h"
#include "aurora_host_service.h"
#include "aurora_session.h"
#include "platform/aurora_session_safety.h"

namespace aurora::session_safety {
  /** @brief Time allowed for Aurora to resume the same session after transport loss. */
  inline constexpr auto resume_grace = std::chrono::seconds(45);

  /** @brief Validate an Aurora session ID before using it on the host. */
  inline bool valid_id(std::string_view id) {
    return aurora_valid_session_hex32(id.data(), id.size());
  }

  /** @brief Mutations allowed over the authenticated session control endpoint. */
  enum class action_t { status, mute_on, mute_off, restore_on, restore_off, lock_on, lock_off, finish, gain_status, gain_set, sas };

  /** @brief Validated session control request. */
  struct request_t {
    std::string_view id;  ///< Session ID from the encrypted launch or resume request.
    action_t action;  ///< Requested operation.
    unsigned gain = 100;  ///< Capture gain percentage for gain_set.
  };

  /** @brief Decode the bounded control query. */
  inline std::optional<request_t> parse(std::string_view query, bool empty_body) {
    aurora_safety_request_t wire {};
    if (!empty_body || !aurora_safety_request(query.data(), query.size(), &wire)) return std::nullopt;
    const std::string_view id {wire.session, 32};
    switch (wire.option) {
      case AURORA_SAFETY_SAS: return request_t {id, action_t::sas};
      case AURORA_SAFETY_STATUS: return request_t {id, action_t::status};
      case AURORA_SAFETY_FINISH: return request_t {id, action_t::finish};
      case AURORA_SAFETY_GAIN_STATUS: return request_t {id, action_t::gain_status};
      case AURORA_SAFETY_GAIN: return request_t {id, action_t::gain_set, static_cast<unsigned>(wire.target)};
      case AURORA_SAFETY_LOCK: return request_t {id, wire.target ? action_t::lock_on : action_t::lock_off};
      case AURORA_SAFETY_MUTE: return request_t {id, wire.target ? action_t::mute_on : action_t::mute_off};
      case AURORA_SAFETY_RESTORE: return request_t {id, wire.target ? action_t::restore_on : action_t::restore_off};
      default: return std::nullopt;
    }
  }

  /** @brief The settings shared by transports for one paired Aurora controller. */
  struct session_t {
    std::string owner;  ///< The exact client certificate that opened this session.
    std::string id;  ///< The controller's fresh logical session ID.
    std::shared_ptr<audio::aurora_live_audio_t> audio;  ///< Confirmed live sound state and audio resources.
    std::atomic_bool streaming {false};  ///< An actual media transport has started delivering video.
    unsigned transports = 1;  ///< Attached physical streaming sessions.
    bool restore_audio = true;  ///< Whether to release the requested mute at final disconnect.
    bool lock_on_end = false;  ///< Whether to lock the local desktop at final disconnect.
    bool finish_requested = false;  ///< An authenticated controller explicitly ended remote control.
    std::optional<bool> mute_target;  ///< Awaiting confirmation by the audio worker.
  };

  /** @brief Serialize ownership, replacement, and final host actions. */
  class sessions_t {
  public:
    /**
     * @brief Record a physical stream starting, including legacy streams with an empty ID.
     * @param owner Paired certificate from the encrypted playback setup.
     * @param id Optional session ID received on launch or resume.
     * @param desired_mute Initial local audio behavior negotiated for playback.
     * @param host_controls Whether the worker may also apply local output and desktop policies.
     * @return Logical session state available to the audio and video workers.
     */
    std::shared_ptr<session_t> attach(std::string_view owner, std::string_view id, bool desired_mute,
                                      bool host_controls = true) {
      std::lock_guard guard {mutex_};
      ++playbacks_;
      const bool matching = session_ && session_->owner == owner && session_->id == id;
      if (session_ && !session_->transports && (!matching || session_->finish_requested)) {
        // An unrelated or explicitly new session owns the interactive desktop now.
        settle(false);
      }
      if (matching && session_) {
        ++session_->transports;
        ++revision_;
        return session_;
      }
      if (session_ || playbacks_ != 1 || owner.empty() || !valid_id(id)) {
        return {};
      }
      session_ = std::make_shared<session_t>();
      session_->owner = owner;
      session_->id = id;
      session_->audio = std::make_shared<audio::aurora_live_audio_t>(host_controls);
      session_->audio->requested_muted.store(host_controls && desired_mute);
      ++revision_;
      return session_;
    }

    /**
     * @brief Drop a physical stream after its workers and privacy state have stopped.
     * @param session The corresponding logical session, if any.
     * @return A revision to expire after the resume grace period.
     */
    std::optional<std::uint64_t> detach(const std::shared_ptr<session_t> &session) {
      std::lock_guard guard {mutex_};
      --playbacks_;
      if (!session || session != session_ || --session_->transports) {
        return {};
      }
      session_->streaming.store(false);
      session_->audio->initialized.store(false);
      if (playbacks_) {
        settle(false);
        return {};
      }
      if (session_->finish_requested) {
        settle(true);
        return {};
      }
      return ++revision_;
    }

    /**
     * @brief Finalize an abandoned session once the same controller can no longer resume.
     * @param revision Revision returned by detach.
     */
    void expire(std::uint64_t revision) {
      std::lock_guard guard {mutex_};
      if (revision_ == revision && session_ && !session_->transports && !playbacks_) {
        settle(true);
      }
    }

    // No grace period or replacement transport may inherit a manual request.
    // Keep finish, detach and reassignment excluded through synchronous dispatch.
    std::unique_lock<std::mutex> try_sas_owner(const std::shared_ptr<session_t> &physical,
                                              std::string_view owner, std::string_view id) {
      std::unique_lock guard {mutex_, std::try_to_lock};
      if (!guard || !physical || session_ != physical || playbacks_ != 1 || physical->transports != 1 ||
          !physical->audio || !physical->audio->host_controls ||
          physical->finish_requested || !physical->streaming.load(std::memory_order_acquire) ||
          owner.empty() || owner != physical->owner || !valid_id(id) || id != physical->id) return {};
      return guard;
    }

    /** @brief Release an already detached session at engine shutdown. */
    void shutdown() {
      std::lock_guard guard {mutex_};
      if (session_ && !session_->transports && !playbacks_) {
        settle(true);
      }
    }

    /**
     * @brief Apply one command from an authenticated client and return confirmed host state.
     * @param owner Certificate verified by the HTTPS server.
     * @param request Strictly parsed session ID and operation.
     * @return Small plaintext wire reply.
     */
    std::string command(std::string_view owner, const request_t &request) {
      std::lock_guard guard {mutex_};
      if (!session_ || owner != session_->owner || request.id != session_->id) {
        return "unavailable";
      }
      auto &session = *session_;
      if (request.action == action_t::finish && !session.transports && !playbacks_) {
        settle(true);
        return "ok 0 1 0 0 0 0";
      }
      const bool streaming = session.streaming.load(std::memory_order_acquire);
      const bool readonly = request.action == action_t::status || request.action == action_t::gain_status;
      if (playbacks_ != 1 || session.transports != 1 || (!streaming && !readonly)) {
        return "unavailable";
      }
      if (session.finish_requested && request.action != action_t::finish && request.action != action_t::status) {
        return "rejected";
      }

      auto &audio = *session.audio;
      const bool starting = request.action == action_t::status &&
                            (!streaming || !audio.initialized.load(std::memory_order_acquire));
      const bool mute_available = audio.host_controls && audio.available.load();
      const bool keep_muted_available = mute_available && audio.keep_muted_available();
      const bool lock_available = audio.host_controls &&
                                  (aurora::host_service::active() || platf::aurora_safety::lock_available());
      switch (request.action) {
        case action_t::sas: return "unsupported";
        case action_t::status:
          break;
        case action_t::mute_on:
        case action_t::mute_off:
          if (!mute_available) return "unsupported";
          if (!aurora::host_service::ordinary_desktop_allowed()) return "unavailable";
          session.mute_target = request.action == action_t::mute_on;
          audio.requested_muted.store(*session.mute_target);
          break;
        case action_t::restore_on:
          if (!audio.host_controls) return "unsupported";
          session.restore_audio = true;
          break;
        case action_t::restore_off:
          if (!keep_muted_available) return "unsupported";
          session.restore_audio = false;
          break;
        case action_t::lock_on:
          if (!lock_available) return "unsupported";
          session.lock_on_end = true;
          break;
        case action_t::lock_off:
          if (!audio.host_controls) return "unsupported";
          session.lock_on_end = false;
          break;
        case action_t::finish:
          session.finish_requested = true;
          break;
        case action_t::gain_set:
          if (request.gain > 100) return "rejected";
          audio.capture_gain.store(request.gain, std::memory_order_relaxed);
          [[fallthrough]];
        case action_t::gain_status:
          return "gain " + std::to_string(audio.capture_gain.load(std::memory_order_relaxed));
      }
      const bool reporting_mute = request.action == action_t::status || request.action == action_t::mute_on
                                 || request.action == action_t::mute_off;
      const bool muted = audio.muted.load();
      if (reporting_mute && !starting && aurora::host_service::ordinary_desktop_allowed()) {
        if (mute_available && audio.requested_muted.load() != muted) {
          return "pending";
        }
        if (session.mute_target) {
          const bool applied = muted == *session.mute_target;
          session.mute_target.reset();
          if (!applied) return "failed";
        }
      }

      const aurora_safety_state_t state {muted, session.restore_audio, session.lock_on_end, mute_available,
                                        keep_muted_available, lock_available, starting};
      char reply[32];
      const auto size = aurora_safety_encode(reply, sizeof(reply), &state);
      return std::string(reply, size);
    }

  private:

    /** @brief Release audio first and then optionally lock the interactive desktop. */
    void settle(bool final) {
      auto session = std::move(session_);
      ++revision_;
      session->audio->finish(!final || session->restore_audio);
      if (final && session->audio->host_controls && session->lock_on_end &&
          aurora::host_service::ordinary_desktop_allowed()) {
        static_cast<void>(platf::aurora_safety::lock_desktop());
      }
    }

    std::mutex mutex_;  ///< Protects transport counts, identity, policies, and final actions.
    std::shared_ptr<session_t> session_;  ///< Sole owner allowed to change the host audio and end policies.
    unsigned playbacks_ = 0;  ///< Number of active physical streams, including legacy clients.
    std::uint64_t revision_ = 0;  ///< Rejects expiration tasks after a resume or change of owner.
  };
}  // namespace aurora::session_safety
