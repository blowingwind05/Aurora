// SPDX-License-Identifier: GPL-3.0-only
// Link with aurora_session_wire.c and aurora_bitrate.c only. This fixture
// neither includes the Windows SAS implementation nor links the host engine.
#include "src/aurora_manual_sas.h"
#include "src/aurora_session_safety.h"
#include <cstdio>
#include <cstdlib>

namespace audio {
  aurora_live_audio_t::~aurora_live_audio_t() = default;
  void aurora_live_audio_t::finish(bool) {}
}
namespace platf::aurora_safety {
  bool lock_desktop() { std::abort(); }
}
#ifdef _WIN32
bool auroraHostServiceMode() { return false; }
AuroraHostServiceDesktop auroraHostServiceDesktop() { std::abort(); }
#endif

#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "failed line %d: %s\n", __LINE__, #expr); return 1; } } while (false)

int main() {
  namespace safety = aurora::session_safety;
  namespace sas = aurora::manual_sas;
  using namespace std::chrono_literals;
  constexpr auto id = "0123456789abcdef0123456789abcdef";
  const auto query = std::string("session=") + id + "&action=sas";
  const auto command = safety::parse(query, true);
  CHECK(command && command->action == safety::action_t::sas && command->id == id);
  CHECK(!safety::parse(query, false));
  for (const auto &bad : {query + "&action=sas", query + "&target=1", query + " ", query + "s",
                          std::string("action=sas&session=") + id, std::string("session=bad&action=sas")})
    CHECK(!safety::parse(bad, true));

  safety::sessions_t sessions;
  auto owner = sessions.attach("cert", id, false);
  CHECK(owner && !sessions.try_sas_owner(owner, "cert", id));
  owner->streaming.store(true);
  CHECK(sessions.try_sas_owner(owner, "cert", id));
  CHECK(!sessions.try_sas_owner(owner, "wrong", id));
  CHECK(!sessions.try_sas_owner(owner, "cert", "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"));
  CHECK(!sessions.try_sas_owner({}, "cert", id));
  owner->finish_requested = true;
  CHECK(!sessions.try_sas_owner(owner, "cert", id));
  owner->finish_requested = false;
  auto overlap = sessions.attach("cert", id, false);
  CHECK(!sessions.try_sas_owner(owner, "cert", id));
  sessions.detach(overlap);
  CHECK(sessions.detach(owner));
  CHECK(!sessions.try_sas_owner(owner, "cert", id));
  auto resumed = sessions.attach("cert", id, false);
  CHECK(!sessions.try_sas_owner(resumed, "cert", id));
  safety::sessions_t watch;
  CHECK(!watch.attach("cert", "", false));
  safety::sessions_t read_only;
  auto limited = read_only.attach("cert", id, false, false);
  limited->streaming.store(true);
  CHECK(!read_only.try_sas_owner(limited, "cert", id));

  const auto now = std::chrono::steady_clock::time_point{} + 60s;
  CHECK(sas::fresh(now - 100ms, now, 5s));
  CHECK(!sas::fresh({}, now, 5s) && !sas::fresh(now - 2s, now, 5s) &&
        !sas::fresh(now - 500ms, now, 500ms) && !sas::fresh(now + 1s, now, 5s));
  sas::admission ok {true, true, true, true, true, true, true, true, true, true, false, sas::policy_state::allowed};
  int calls = 0;
  const auto mock = [&]() {
    ++calls;
    return true;
  };
  auto denied = ok;
  denied.service = false;
  CHECK(sas::request(denied, mock) == "unsupported");
  for (auto member : {&sas::admission::system_worker, &sas::admission::running, &sas::admission::encrypted,
                      &sas::admission::keyboard, &sas::admission::sent_video, &sas::admission::control_live,
                      &sas::admission::display_stable, &sas::admission::ordinary_desktop, &sas::admission::current_epoch}) {
    denied = ok;
    denied.*member = false;
    CHECK(sas::request(denied, mock) == "rejected");
  }
  denied = ok;
  denied.locked.reset();
  CHECK(sas::request(denied, mock) == "rejected");
  denied.locked = true;
  CHECK(sas::request(denied, mock) == "rejected");
  denied = ok;
  for (unsigned policy : {0u, 2u}) {
    denied.policy = sas::classify_policy(false, true, policy);
    CHECK(denied.policy == sas::policy_state::explicitly_disabled);
    CHECK(sas::request(denied, mock) == "policy-disabled");
  }
  denied.policy = sas::classify_policy(false, false, 1);
  CHECK(denied.policy == sas::policy_state::unknown);
  CHECK(sas::request(denied, mock) == "failed");
  denied.policy = sas::classify_policy(false, true, 4);
  CHECK(denied.policy == sas::policy_state::unknown);
  CHECK(sas::request(denied, mock) == "failed" && calls == 0);

  // Explicit service-allowing policies (1 or 3) submit directly without modifying policy.
  ok.policy = sas::classify_policy(false, true, 1);
  CHECK(ok.policy == sas::policy_state::allowed);
  CHECK(sas::request(ok, mock) == "requested" && calls == 1);
  ok.policy = sas::classify_policy(false, true, 3);
  CHECK(ok.policy == sas::policy_state::allowed);
  CHECK(sas::request(ok, mock) == "requested" && calls == 2);

  // Missing policy must leave the machine unchanged and skip dispatch.
  ok.policy = sas::classify_policy(true, false, 0);
  CHECK(ok.policy == sas::policy_state::unconfigured);
  CHECK(sas::request(ok, mock) == "policy-disabled" && calls == 2);
  ok.policy = sas::policy_state::allowed;
  CHECK(sas::request(ok, [&]() { ++calls; return false; }) == "failed" && calls == 3);
  std::puts("Manual SAS mock: parser, binding, control, console, policy and single dispatch passed");
}
