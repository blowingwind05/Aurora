// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "src/AuroraHostSecurityRequest.h"
#include "src/aurora_manual_sas.h"
#include <mutex>

namespace aurora::manual_sas {
  inline constexpr wchar_t PolicySubKey[] = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Policies\\System";
  inline constexpr wchar_t PolicyValueName[] = L"SoftwareSASGeneration";

  inline policy_state service_policy() {
    DWORD value = 0;
    DWORD size = sizeof(value);
    const auto status = RegGetValueW(HKEY_LOCAL_MACHINE, PolicySubKey,
                     PolicyValueName, RRF_RT_REG_DWORD | RRF_SUBKEY_WOW6464KEY,
                     nullptr, &value, &size);
    return classify_policy(status == ERROR_FILE_NOT_FOUND || status == ERROR_PATH_NOT_FOUND,
                           status == ERROR_SUCCESS && size == sizeof(value), value);
  }

  inline std::optional<bool> worker_console_locked() {
    DWORD session = 0;
    if (!ProcessIdToSessionId(GetCurrentProcessId(), &session) ||
        !Aurora::HostService::sessionOwnedBy(session, auroraHostServiceOwnerSid())) return {};
    // Requires an active local console, WTSActive and a known lock flag.
    return Aurora::HostService::readConsoleLockFlag(session);
  }

  // Only this worker can request the fixed operation for its lifetime.
  // The host owns the session lock until the service acknowledges or times out.
  inline bool submit_service_request() {
    using namespace Aurora::HostService;
    static std::mutex gate;
    static bool outstanding = false;
    std::unique_lock lock(gate, std::try_to_lock);
    if (!lock) return false;
    const auto pid = GetCurrentProcessId();
    Handle request(OpenEventW(EVENT_MODIFY_STATE | SYNCHRONIZE, FALSE, securityEventName(pid, L"Request").c_str()));
    Handle accepted(OpenEventW(SYNCHRONIZE, FALSE, securityEventName(pid, L"Submitted").c_str()));
    Handle rejected(OpenEventW(SYNCHRONIZE, FALSE, securityEventName(pid, L"Rejected").c_str()));
    if (!request || !accepted || !rejected) return false;
    const HANDLE replies[] = {accepted.get(), rejected.get()};
    // Drain a late reply before accepting a new command. Never replay a timeout.
    if (outstanding) {
      const auto old = WaitForMultipleObjects(2, replies, FALSE, 0);
      if (old != WAIT_OBJECT_0 && old != WAIT_OBJECT_0 + 1) return false;
      outstanding = false;
    }
    if (!SetEvent(request.get())) return false;
    const auto status = WaitForMultipleObjects(2, replies, FALSE, 1200);
    if (status == WAIT_TIMEOUT || status == WAIT_FAILED) {
      // If the service has not taken the signal, cancel it locally.
      outstanding = WaitForSingleObject(request.get(), 0) != WAIT_OBJECT_0;
    }
    return status == WAIT_OBJECT_0;
  }
}
