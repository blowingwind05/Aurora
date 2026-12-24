// SPDX-License-Identifier: GPL-3.0-only
// Pure admission and reply checks. This fixture never creates a network client.
#include "backend/aurora-paired-control.h"
#include "session-control/SessionControlCodec.h"
#include <cstdio>

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "failed line %d\n", __LINE__); return 1; } } while (0)
int main()
{
    using namespace Aurora::Stream;
    using Control::Status;
    using Action = SessionSafetyAction;
    const QString endpoint = "127.0.0.1:48989";
    const QString uuid = "5a122163-9a98-46bd-9032-8e9e2a8b8bf5";
    const QString id(32, 'a');
    QStringList args{"session-safety", endpoint, uuid, id, "sas"};
    const auto token = QUuid::createUuid();
    AuroraManualSafety binding;
    CHECK(!binding.matches(args) && !binding.admit(token));
    qunsetenv(Aurora::StreamSession::SasAllowed);
    binding.activate(endpoint, uuid, id, true);
    CHECK(!binding.active());
    qputenv(Aurora::StreamSession::SasAllowed, "1");
    binding.activate(endpoint, uuid, id, false);
    CHECK(!binding.active());
    binding.activate(endpoint, uuid, id, true);
    CHECK(binding.matches(args));
    for (int i = 0; i < args.size(); ++i) {
        auto changed = args;
        changed[i].append('x');
        CHECK(!binding.matches(changed));
    }
    CHECK(!binding.admit({}) && binding.admit(token) && !binding.admit(token));
    binding.revoke();
    binding.activate(endpoint, uuid, id, true);
    CHECK(!binding.active() && !binding.matches(args) && !binding.admit(QUuid::createUuid()));
    const QByteArray wire = "session=" + id.toLatin1() + "&action=sas";
    aurora_safety_request_t request{};
    CHECK(aurora_safety_request(wire.constData(), wire.size(), &request) && request.option == AURORA_SAFETY_SAS);
    CHECK(Control::safetyArgument(Action::Sas, {}) == "sas");
    CHECK(Control::safetyReply("requested", Action::Sas).status == Status::Accepted);
    CHECK(Control::safetyReply("policy-disabled", Action::Sas).status == Status::SafetyPolicyDisabled);
    CHECK(Control::safetyReply("unsupported", Action::Sas).status == Status::CapabilityUnavailable);
    CHECK(Control::safetyReply("rejected", Action::Sas).status == Status::SafetyRejected);
    CHECK(Control::safetyReply("failed", Action::Sas).status == Status::SafetyFailed);
    for (const auto* bad : {"requested\n", "pending", "ok 0 1 0 1 1 1", "gain 100"})
        CHECK(Control::safetyReply(bad, Action::Sas).status == Status::Unconfirmed);
    for (const auto action : {Action::Status, Action::Finish, Action::LockOn, Action::GainStatus}) {
        CHECK(Control::safetyReply("requested", action).status == Status::Unconfirmed);
        CHECK(Control::safetyReply("policy-disabled", action).status == Status::Unconfirmed);
    }
    std::puts("PASS manual action admission, revocation, replay prevention, SAS-only responses");
}
