// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <charconv>
#include <string>
#include <string_view>

namespace aurora::startup {
  // Simple-Web-Server handles Content-Length, Connection: close and idle
  // timeout. Each subsequent HTTPS request still runs route authorization.
  template<class Response>
  void write_xml(Response &response, const std::string &xml, [[maybe_unused]] bool https) {
    response.write(xml);
#ifdef AURORA_SUNSHINE_HOST
    response.close_connection_after_response = !https;
#else
    response.close_connection_after_response = true;
#endif
  }

  // Only advertise an unambiguous, command-free Desktop. Other catalogs
  // still require the normal /applist selection.
  template<class Tree, class Apps>
  void add_capabilities(Tree &tree, const Apps &apps) {
    tree.put("root.AuroraRtspBatch", 1);
    std::string_view id;
    for (const auto &app : apps) {
      if (app.name != "Desktop") continue;
      if (!id.empty() || !app.cmd.empty() || !app.detached.empty() ||
          !app.prep_cmds.empty() || app.elevated || app.id.empty()) return;
      id = app.id;
    }
    if (id.empty()) return;
    int value = 0;
    const auto end = id.data() + id.size();
    const auto parsed = std::from_chars(id.data(), end, value);
    if (parsed.ec == std::errc{} && parsed.ptr == end && value > 0 && id.front() != '0') {
      tree.put("root.AuroraDesktopAppId", value);
    }
  }
}  // namespace aurora::startup
