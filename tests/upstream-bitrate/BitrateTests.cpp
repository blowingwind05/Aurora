// SPDX-License-Identifier: GPL-3.0-only
#include "../../desktop/runtime/stream/qt-session/QtBitrate.h"
#include "../../desktop/runtime/host/VideoBitrateControl.h"

#include <QtGlobal>

#include <future>
#include <thread>

namespace {

void require(bool condition, const char* message)
{
    if (!condition)
        qFatal("%s", message);
}

} // namespace

int main()
{
    namespace HostBitrate = aurora::video_bitrate;
    namespace ClientBitrate = AuroraBitrate;

    const std::string token = HostBitrate::make_token({0x18, 0xfe}, 1);
    const ClientBitrate::Request statusRequest{};
    const auto statusQuery = ClientBitrate::query(statusRequest);
    const auto status = HostBitrate::parse(statusQuery.toStdString(), true);
    require(status && status->token.empty(), "Host accepts the client's status request");

    const HostBitrate::budget_t budget{12000, 20, 192, 0};
    HostBitrate::control_t control(token, budget);
    require(control.status() == "unavailable", "Control requires an attached encoder");
    control.attach(budget.encoder_kbps(budget.initial_kbps));
    require(!ClientBitrate::validatedLine(statusRequest, QByteArray::fromStdString(control.status())).isEmpty(),
            "Client accepts the host's status response");

    const ClientBitrate::Request set{QByteArray::fromStdString(token), "6000", 0};
    const auto query = ClientBitrate::query(set).toStdString();
    const auto snapshot = control.status();
    char mobileQuery[AURORA_BITRATE_QUERY_BYTES];
    require(aurora_bitrate_plan(snapshot.data(), snapshot.size(), 6000, mobileQuery, sizeof(mobileQuery)) == 6000 &&
            query == mobileQuery, "Mobile and desktop submit the same query to the host");
    const auto change = HostBitrate::parse(query, true);
    require(change && change->kbps == 6000, "Host parses the client's requested bitrate");
    require(!HostBitrate::parse(query, false), "Host requires an empty request body");
    require(control.submit({token, budget.initial_kbps + 1, 0}) == "rejected",
            "An out-of-budget request is rejected before consuming a revision");
    require(control.submit(*change).empty(), "Host queues a change in the negotiated budget");
    require(control.submit(*change) == "busy", "Host only queues one change at a time");

    for (int i = 0; i < 3; ++i) {
        control.apply([](int) { return std::optional<int>{}; });
        require(control.status() == "busy", "Delayed IDR keeps the original request in progress");
        require(control.submit(*change) == "busy", "A warmup cannot be overtaken");
    }
    control.apply([](int target) { return target + 1; });
    const auto applied = QByteArray::fromStdString(control.await());
    require(aurora_bitrate_confirm(snapshot.data(), snapshot.size(), 6000, applied.constData(), applied.size()) == 6000,
            "Mobile accepts the host's live encoder acknowledgement");
    require(!ClientBitrate::validatedLine(set, applied).isEmpty(), "Client accepts the matching encoder acknowledgement");
    const ClientBitrate::Request anotherTarget{set.session, "8000"};
    require(ClientBitrate::validatedLine(anotherTarget, applied).isEmpty(), "Client rejects an acknowledgement for another target");

    ClientBitrate::Confirmation confirmed;
    require(ClientBitrate::parseConfirmation(set, applied, confirmed) && confirmed.revision == 1 &&
            confirmed.encoderKbps == budget.encoder_kbps(6000) + 1,
            "An accepted change records the encoder's rounded rate and advances one revision");
    require(control.submit(*change) == "stale", "Repeating an old revision cannot overwrite the result");
    const ClientBitrate::Request wrongRevision{set.session, set.kbps, 1};
    require(ClientBitrate::validatedLine(wrongRevision, applied).isEmpty(), "Client rejects an acknowledgement for the wrong revision");

    require(control.submit({token, 8000, 1}).empty(), "A fresh revision may be queued");
    require(control.await() == "expired", "A request that never reached the driver expires");
    control.apply([](int) {
        qFatal("An expired request must never enter the driver");
        return 0;
    });
    require(control.submit({token, 8000, 1}) == "stale", "Expiry still consumes the queued revision");

    require(control.submit({token, 8000, 2}).empty(), "The next revision can be accepted");
    std::promise<void> applying;
    std::promise<void> finish;
    auto release = finish.get_future();
    std::thread driver([&] {
        control.apply([&](int target) {
            applying.set_value();
            release.wait();
            return target;
        });
    });
    applying.get_future().wait();
    require(control.await() == "pending", "A started driver call has an unresolved result after timeout");
    require(control.status() == "busy", "Status cannot advertise a writable revision while the driver is still running");
    require(control.submit({token, 9000, 3}) == "busy", "Timeout does not free an executing slot");
    finish.set_value();
    driver.join();
    ClientBitrate::Confirmation recovered;
    require(ClientBitrate::parseConfirmation(statusRequest, QByteArray::fromStdString(control.status()), recovered) &&
            recovered.requestedKbps == 8000 && recovered.revision == 3,
            "Status confirms the eventual result of a timed-out driver call");

    require(control.submit({token, 9000, 3}).empty(), "Another change can be accepted after reconciliation");
    control.detach();
    require(control.await() == "unavailable", "Encoder teardown cancels queued work");
    require(control.resume_target() == recovered.encoderKbps, "A rebuild resumes at the last confirmed target");
    control.attach(control.resume_target());
    require(control.submit({token, 9000, 3}) == "stale", "Rebuild does not reuse a consumed revision");
    require(control.submit({token, 9000, 4}).empty(), "A rebuilt encoder can accept the next revision");
    control.apply([](int) { return 0; });
    require(control.await() == "failed", "Driver rejection is a definitive failure");
    require(ClientBitrate::parseConfirmation(statusRequest, QByteArray::fromStdString(control.status()), recovered) &&
            recovered.requestedKbps == 8000 && recovered.revision == 5,
            "Driver rejection preserves the last confirmed rate and consumes the revision");
    control.detach();
    const int rebuiltRate = recovered.requestedKbps + 1;
    control.attach(rebuiltRate);
    require(ClientBitrate::parseConfirmation(statusRequest, QByteArray::fromStdString(control.status()), recovered) &&
            recovered.requestedKbps == 8000 && recovered.encoderKbps == rebuiltRate && recovered.revision == 5,
            "A rebuilt encoder reports its actual target and keeps live control available");
    require(control.resume_target() == rebuiltRate, "Another rebuild starts from the current encoder target");
    require(control.submit({token, 9000, 5}).empty(), "A rebuilt encoder with a different target still accepts changes");
    control.apply([](int target) { return target; });
    require(control.await().starts_with("applied "), "The rebuilt encoder can confirm the next change");
    control.close();
    require(control.status() == "unavailable", "Ending the session revokes status");
    require(control.submit(*change) == "unavailable", "Ending the session revokes changes");
    const auto ceiling = HostBitrate::parse_live_ceiling("150000");
    require(ceiling == ClientBitrate::MaxKbps, "The launch ceiling matches the client's requested maximum");
    for (const auto invalid : {"", "499", "150001", "0150000", "+150000", "150000&x"}) {
        require(HostBitrate::parse_live_ceiling(invalid) == 0, "Invalid ceilings preserve legacy behavior");
    }

    const HostBitrate::budget_t separateCeiling{40000, 20, 192, 0, ceiling};
    HostBitrate::control_t expanded(token, separateCeiling);
    expanded.attach(separateCeiling.encoder_kbps(separateCeiling.initial_kbps));
    ClientBitrate::Confirmation initial;
    require(ClientBitrate::parseConfirmation(statusRequest, QByteArray::fromStdString(expanded.status()), initial) &&
            initial.requestedKbps == 40000 && initial.encoderKbps == separateCeiling.encoder_kbps(40000) &&
            initial.maximumKbps == 150000 && initial.revision == 0,
            "A larger ceiling does not change the initial encoder target or reported rate");
    require(expanded.submit({token, 150001, 0}) == "rejected", "The expanded session still enforces its ceiling");
    require(expanded.submit({token, 150000, 0}).empty(), "The current encoder accepts a request beyond the starting rate");
    expanded.apply([&](int target) {
        require(target == separateCeiling.encoder_kbps(150000), "Increasing the rate uses the same overhead calculation");
        return 150001;
    });
    const ClientBitrate::Request fullRate{QByteArray::fromStdString(token), "150000", 0};
    ClientBitrate::Confirmation fullRateReply;
    require(ClientBitrate::parseConfirmation(fullRate, QByteArray::fromStdString(expanded.await()), fullRateReply) &&
            fullRateReply.encoderKbps == 150001 && fullRateReply.maximumKbps == 150000 &&
            expanded.resume_target() == 150000,
            "Observed encoder bitrate does not raise the configured ceiling");

    HostBitrate::control_t unsupported(token, budget);
    unsupported.attach(0);
    require(unsupported.status() == "unsupported", "Unsupported encoders can be distinguished from rebuilding encoders");
}
