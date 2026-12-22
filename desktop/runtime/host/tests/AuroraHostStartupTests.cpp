// SPDX-License-Identifier: GPL-3.0-only
#include "../../../upstream/sunshine-aurora/src/aurora_startup.h"
#include <map>
#include <stdexcept>
#include <vector>

struct App {
    std::string name = "Desktop", id = "12345", cmd;
    std::vector<std::string> detached, prep_cmds;
    bool elevated = false;
};

struct Tree {
    std::map<std::string, int> fields;
    void put(const std::string &name, int value) { fields[name] = value; }
};

struct Response {
    bool close_connection_after_response = false;
    std::string body;
    void write(const std::string &value) { body = value; }
};

void check(bool condition) {
    if (!condition) throw std::runtime_error("host startup contract failed");
}

int main() {
    for (bool https : {true, false}) {
        Response response;
        aurora::startup::write_xml(response, "<root/>", https);
        check(response.body == "<root/>" && response.close_connection_after_response == !https);
    }
    auto desktop = [](std::vector<App> apps) {
        Tree tree;
        aurora::startup::add_capabilities(tree, apps);
        check(tree.fields.at("root.AuroraRtspBatch") == 1);
        return tree.fields["root.AuroraDesktopAppId"];
    };
    App other;
    other.name = "Other";
    check(desktop({other, App{}}) == 12345);
    check(!desktop({}) && !desktop({other}) && !desktop({App{}, App{}}));
    for (auto id : {"", "0", "-1", "01", "12x", "2147483648"}) {
        App app;
        app.id = id;
        check(!desktop({app}));
    }
    App cmd, detached, prep, elevated;
    cmd.cmd = "command";
    detached.detached.emplace_back("command");
    prep.prep_cmds.emplace_back("command");
    elevated.elevated = true;
    for (const auto &app : {cmd, detached, prep, elevated}) check(!desktop({app}));
}
