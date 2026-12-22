// SPDX-License-Identifier: GPL-3.0-only
#include "aurora_display_wire.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <string.h>

static aurora_display_command_t parse(const char *text) {
    aurora_display_command_t result;
    assert(aurora_display_query_parse(text, strlen(text), &result));
    return result;
}

static void round_trip(const char *name, aurora_display_operation_t op, uint32_t id,
                       int width, int height, int fps, const char *expected) {
    aurora_display_query_t q;
    assert(aurora_display_query_build(name, id, width, height, fps, &q));
    assert(!strcmp(q.query, expected));
    const aurora_display_command_t c = parse(q.query);
    assert(c.operation == op && c.width == (uint32_t)width && c.height == (uint32_t)height && c.fps == (uint32_t)fps);
    assert(c.id == (op == AURORA_DISPLAY_CREATE ? 0 : id));
    assert(c.request == (op == AURORA_DISPLAY_CREATE ? id : 0));
    if (c.request) {
        assert(!strcmp(q.path, "aurora-session-displays-v2"));
        const aurora_display_command_t legacy = parse(q.legacy_query);
        assert(legacy.operation == AURORA_DISPLAY_CREATE && !legacy.request && !legacy.width);
    } else {
        assert(!strcmp(q.path, "aurora-session-displays") && !*q.legacy_query);
    }
}

int main(void) {
    aurora_display_query_t color;
    assert(aurora_display_query_build_chroma("configure", 7, 1920, 1080, 60, 444, &color));
    assert(parse(color.query).chroma == 444);
    assert(aurora_display_query_build_chroma("configure", 7, 1920, 1080, 60, 420, &color));
    assert(parse(color.query).chroma == 420);
    assert(!aurora_display_query_build_chroma("configure", 7, 1920, 1080, 60, 422, &color));
    assert(!aurora_display_query_build_chroma("select", 7, 0, 0, 0, 444, &color));
    assert(!aurora_display_query_build_chroma("cadence", 7, 1920, 1080, 60, 444, &color));
    assert(parse("operation=configure&id=7&width=320&height=200&fps=30").chroma == 0);
    round_trip("list", AURORA_DISPLAY_LIST, 0, 0, 0, 0, "operation=list");
    round_trip("create", AURORA_DISPLAY_CREATE, 0, 0, 0, 0, "operation=create");
    round_trip("create", AURORA_DISPLAY_CREATE, UINT32_MAX, 0, 0, 0, "operation=create&request=4294967295");
    round_trip("select", AURORA_DISPLAY_SELECT, UINT32_MAX, 0, 0, 0, "operation=select&id=4294967295");
    round_trip("remove", AURORA_DISPLAY_REMOVE, 1, 0, 0, 0, "operation=remove&id=1");
    round_trip("configure", AURORA_DISPLAY_CONFIGURE, 7, 320, 200, 30,
               "operation=configure&id=7&width=320&height=200&fps=30");
    round_trip("cadence", AURORA_DISPLAY_CADENCE, 8, 7680, 4320, 240,
               "operation=cadence&id=8&width=7680&height=4320&fps=240");

    aurora_display_command_t c = parse("request=0042&fps=59&height=1080&operation=create&width=1920");
    char query[AURORA_DISPLAY_QUERY_LIMIT];
    assert(aurora_display_query_format(&c, query, sizeof(query)));
    assert(!strcmp(query, "operation=create&width=1920&height=1080&fps=59&request=42"));
    c = parse(query);
    assert(c.operation == AURORA_DISPLAY_CREATE && c.request == 42 && !c.id &&
           c.width == 1920 && c.height == 1080 && c.fps == 59);
    c.request = 0;
    assert(aurora_display_query_format(&c, query, sizeof(query)));
    assert(parse(query).width == 1920 && !parse(query).request);
    assert(!aurora_display_query_format(&c, query, strlen(query)));

    const char *invalid[] = {
        "", "operation=", "id=1", "operation=get", "&operation=list", "operation=list&",
        "operation=list&&id=1", "operation=list&operation=list", "operation=list&unknown=1",
        "operation=list&id=1", "operation=select", "operation=select&id=", "operation=select&id=0",
        "operation=remove&id=4294967296", "operation=remove&id=1&id=2", "operation=remove&id=%31",
        "operation=select&id=+1", "operation=select&id= 1", "operation=select&id=1x",
        "operation=create&id=1", "operation=create&request=-1", "operation=create&request=0",
        "operation=create&request=1&request=2", "operation=create&width=1920&height=1080",
        "operation=create&width=1920&width=1920&height=1080&fps=60",
        "operation=configure&id=1&width=320&height=200&fps=30&request=1",
        "operation=configure&id=1&width=320&height=201&fps=30",
        "operation=cadence&id=1&width=320&height=200&fps=241",
        "operation=cadence&id=1&width=4294967616&height=200&fps=30"
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i)
        assert(!aurora_display_query_parse(invalid[i], strlen(invalid[i]), &c));

    const char embedded[] = "operation=list\0&id=1";
    assert(!aurora_display_query_parse(embedded, sizeof(embedded) - 1, &c));
    char limit[AURORA_DISPLAY_QUERY_LIMIT + 1] = "operation=select&id=";
    const size_t prefix = strlen(limit);
    memset(limit + prefix, '0', sizeof(limit) - prefix);
    limit[sizeof(limit) - 2] = '1';
    assert(aurora_display_query_parse(limit, sizeof(limit) - 1, &c) && c.id == 1);
    assert(!aurora_display_query_parse(limit, sizeof(limit), &c));
    return 0;
}
