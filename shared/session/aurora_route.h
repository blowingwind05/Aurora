// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef enum aurora_route_kind_e {
    AURORA_ROUTE_NONE       = 0,
    AURORA_ROUTE_LAN        = 1,
    AURORA_ROUTE_TAILNET    = 2,
    AURORA_ROUTE_PUBLIC_V6  = 3
} aurora_route_kind_t;

// Only measured path evidence belongs here. A local forwarder does not imply DERP.
enum { AURORA_PATH_INTERVAL_MS = 3000, AURORA_PATH_EXPIRE_MS = 8000, AURORA_PATH_REPLY_MS = 2500 };
typedef enum aurora_path_kind {
    AURORA_PATH_UNKNOWN, AURORA_PATH_DIRECT, AURORA_PATH_DERP, AURORA_PATH_PEER_RELAY
} aurora_path_kind_t;
typedef struct aurora_path_history {
    aurora_path_kind_t first, current, stable;
    int64_t observed_ms, changed_ms;
    bool seen;
} aurora_path_history_t;
bool aurora_path_observe(aurora_path_history_t *history, const char *value, size_t length,
                         int64_t requested_ms, int64_t now_ms);
bool aurora_path_expire(aurora_path_history_t *history, int64_t now_ms);
const char *aurora_path_name(aurora_path_kind_t path);
// UTF-8 label for a measured Tailscale path, independent of wire tokens.
const char *aurora_tailnet_path_label(aurora_path_kind_t path);

typedef struct aurora_route_candidate_s {
    aurora_route_kind_t kind;
    bool                reachable;
    bool                cert_verified;
    uint32_t            median_rtt_ms;
    uint32_t            jitter_ms;
    uint8_t             loss_percent; /* 0..100 */
    uint8_t             probe_successes;
} aurora_route_candidate_t;

/* Returns index of best candidate, or -1 if none is usable. */
int aurora_route_select_best(
    const aurora_route_candidate_t* candidates,
    size_t                          count);

bool aurora_route_should_migrate(
    const aurora_route_candidate_t* active_route,
    const aurora_route_candidate_t* challenger,
    bool                            privacy_allows_replacement);

enum { AURORA_ROUTE_RECHECK_MS = 30000, AURORA_ROUTE_COOLDOWN_MS = 30000,
       AURORA_ROUTE_ROUND_MS = 12000, AURORA_ROUTE_PROBE_MS = 1500 };
typedef struct aurora_route_quality {
    int successfulChecks;
    int medianMilliseconds;
} aurora_route_quality_t;
typedef struct aurora_route_decision {
    bool prefer;
    bool stop_comparison;
} aurora_route_decision_t;

// Initial connection tries LAN, then the authenticated tailnet. Public v6
// requires a separate verified offer and does not enter this queue.
// Local route lookup only. No datagrams or third-party connectivity probes.
bool aurora_route_ipv6_egress(const char *literal);
int aurora_route_initial(bool lan, bool tailnet, unsigned index);
bool aurora_route_parse(const char *data, size_t size, aurora_route_quality_t *out);
bool aurora_route_better(aurora_route_quality_t current, aurora_route_quality_t candidate);
bool aurora_route_healthy_lan(aurora_route_quality_t sample);
aurora_route_decision_t aurora_route_compare(aurora_route_quality_t current, aurora_route_quality_t candidate,
    const aurora_route_quality_t *best, bool lan, bool recovering);

// Endpoints, identity and transport leases stay with the owner of the session.
// Only pass candidates already bound to that session.
typedef struct aurora_route_plan {
    bool enabled, discover_lan, try_tailnet, try_public;
    int delay_ms;
} aurora_route_plan_t;
aurora_route_plan_t aurora_route_plan_build(aurora_route_kind_t active,
    bool has_tailnet, bool has_public, int cooldown_ms, bool recovery);

typedef struct aurora_route_survey {
    aurora_route_quality_t current, best;
    bool has_best, recovering;
} aurora_route_survey_t;
aurora_route_decision_t aurora_route_consider(aurora_route_survey_t *survey,
    aurora_route_quality_t sample, bool lan);

// Three authenticated serverinfo timings, negative on failed checks.
aurora_route_quality_t aurora_route_measure(const int32_t times[3]);
enum { AURORA_CHECK_LAN = 1, AURORA_CHECK_TAILNET = 2, AURORA_CHECK_PUBLIC = 4,
       AURORA_ROUTE_SAMPLE_LIMIT = 10 };
// A new network or transport loss bypasses both timers. Ordinary ticks still honor cooldown.
int aurora_route_check_flags(int active, bool has_tailnet, bool has_public,
    bool network_changed, int64_t since_last_ms, bool recovery, bool cooling);
// Rows contain kind plus three timings. Row zero is the current route.
// Nonnegative: preferred index. Negative: stop probing and use -(result+1).
int aurora_route_pick(const int32_t *samples, size_t count, bool recovering);
// Only the fork's explicit control-transport loss is eligible for recovery.
enum { AURORA_TRANSPORT_LOST = -105 };
bool aurora_route_transport_lost(int termination_code);

#ifdef __cplusplus
}
#endif
