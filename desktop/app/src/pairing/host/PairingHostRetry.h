// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <QTimer>
#include <algorithm>

namespace Aurora::Pairing {

// One recovery timer per active account. Repeated status notifications must
// neither postpone a pending retry nor trigger a tight stop/start loop.
class PairingHostRetry {
public:
    PairingHostRetry() { timer.setSingleShot(true); }
    QTimer timer;

    void reset()
    {
        timer.stop();
        delayMs_ = 250;
    }

    void schedule()
    {
        if (timer.isActive()) return;
        timer.start(delayMs_);
        delayMs_ = std::min(2000, 2 * delayMs_);
    }

    template<class Host>
    void ensure(Host &host, bool retryDue)
    {
        using Phase = typename Host::Phase;
        if (host.phase() == Phase::Listening) {
            reset();
            return;
        }
        if (host.phase() == Phase::Checking || host.phase() == Phase::Opening)
            return;
        if (timer.isActive()) return;
        if (host.phase() == Phase::Failed) {
            if (!retryDue) return schedule();
            host.stop();
        }
        if (host.phase() == Phase::Stopped && !host.start())
            schedule();
    }

private:
    int delayMs_ = 250;
};

} // namespace Aurora::Pairing
