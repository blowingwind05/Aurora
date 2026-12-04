// SPDX-License-Identifier: GPL-3.0-only
#include "BundledAgent.h"

#include <QDir>
#include <QFileInfo>
#include <QProcess>

#if defined(Q_OS_WIN)
#include <windows.h>
#elif defined(Q_OS_UNIX)
#include <signal.h>
#include <unistd.h>
#endif

namespace Aurora::Host {
namespace {

constexpr int agentLaunchWaitMs = 4000;
constexpr int agentStopWaitMs = 3000;

#if defined(Q_OS_WIN)
struct CloseWinJobHandle
{
    void operator()(HANDLE handle) const { CloseHandle(handle); }
};
using WinJobHandle = std::unique_ptr<void, CloseWinJobHandle>;

WinJobHandle createAgentJob()
{
    WinJobHandle job(CreateJobObjectW(nullptr, nullptr));
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!job || !SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation, &limits, sizeof(limits)))
        return {};
    return job;
}
#endif

} // namespace

struct BundledAgent::Impl
{
    QProcess process;
#if defined(Q_OS_WIN)
    WinJobHandle job;
#endif
};

BundledAgent::BundledAgent(HostLayout layout)
    : layout_(std::move(layout)), impl_(std::make_unique<Impl>())
{
}

BundledAgent::~BundledAgent()
{
    stop();
}

bool BundledAgent::start(QString &error)
{
    error.clear();
    if (running())
        return true;
    if (!layout_.hasAgentPayload())
        return false;

    const auto exe = layout_.agentExecutable();
    const QFileInfo exeInfo(exe);
#if defined(Q_OS_WIN)
    auto job = createAgentJob();
    if (!job) {
        error = QStringLiteral("无法为内置 AuroraAgent 创建进程作业容器。");
        return false;
    }
    impl_->process.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *arguments) {
        arguments->flags |= CREATE_NO_WINDOW;
    });
#endif

    QStringList args{
        QStringLiteral("-listen"),
        QStringLiteral("0.0.0.0:%1").arg(defaultPort),
        QStringLiteral("-trust-loopback"),
        QStringLiteral("-sunshine-state"),
        layout_.stateFile(),
    };

    impl_->process.setWorkingDirectory(exeInfo.absolutePath());
    impl_->process.setProcessChannelMode(QProcess::ForwardedChannels);
    impl_->process.start(exe, args);
    if (!impl_->process.waitForStarted(agentLaunchWaitMs)) {
        error = QStringLiteral("无法启动内置 AuroraAgent 伴生服务。");
        return false;
    }

#if defined(Q_OS_WIN)
    HANDLE child = OpenProcess(PROCESS_SET_QUOTA | PROCESS_TERMINATE, FALSE, DWORD(impl_->process.processId()));
    if (!child) {
        impl_->process.kill();
        impl_->process.waitForFinished(agentStopWaitMs);
        error = QStringLiteral("无法绑定内置 AuroraAgent 进程句柄。");
        return false;
    }
    const bool assigned = AssignProcessToJobObject(job.get(), child) != FALSE;
    CloseHandle(child);
    if (!assigned) {
        impl_->process.kill();
        impl_->process.waitForFinished(agentStopWaitMs);
        error = QStringLiteral("无法将内置 AuroraAgent 纳入生命周期守护。");
        return false;
    }
    impl_->job = std::move(job);
#endif
    return true;
}

void BundledAgent::stop()
{
    if (!impl_)
        return;
    if (impl_->process.state() != QProcess::NotRunning) {
        impl_->process.terminate();
        if (!impl_->process.waitForFinished(agentStopWaitMs)) {
#if defined(Q_OS_WIN)
            if (impl_->job) {
                impl_->job.reset();
                impl_->process.waitForFinished(1000);
                return;
            }
#endif
            impl_->process.kill();
            impl_->process.waitForFinished(1000);
        }
    }
#if defined(Q_OS_WIN)
    impl_->job.reset();
#endif
}

bool BundledAgent::running() const
{
    return impl_ && impl_->process.state() == QProcess::Running;
}

} // namespace Aurora::Host
