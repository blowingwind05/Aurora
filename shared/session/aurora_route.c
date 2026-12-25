// SPDX-License-Identifier: GPL-3.0-only
#include "aurora_route.h"
#include <string.h>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

bool aurora_route_ipv6_egress(const char *literal) {
    if (!literal || !*literal) return false;
    char address[INET6_ADDRSTRLEN];
    size_t n = strlen(literal);
    if (n >= 2 && literal[0] == '[' && literal[n-1] == ']') { ++literal; n -= 2; }
    if (!n || n >= sizeof(address)) return false;
    memcpy(address, literal, n);
    address[n] = 0;
    struct sockaddr_in6 remote = {0}, local = {0};
    remote.sin6_family = AF_INET6;
#ifdef __APPLE__
    remote.sin6_len = sizeof(remote);
#endif
    remote.sin6_port = htons(48984);
    if (inet_pton(AF_INET6, address, &remote.sin6_addr) != 1 ||
        (remote.sin6_addr.s6_addr[0] & 0xe0) != 0x20) return false;
#ifdef _WIN32
    SOCKET fd = socket(AF_INET6, SOCK_DGRAM, IPPROTO_UDP);
    if (fd == INVALID_SOCKET) return false;
    int size = sizeof(local);
#else
    int fd = socket(AF_INET6, SOCK_DGRAM, IPPROTO_UDP);
    if (fd < 0) return false;
    socklen_t size = sizeof(local);
#endif
    const bool usable = connect(fd, (const struct sockaddr *)&remote, sizeof(remote)) == 0 &&
        getsockname(fd, (struct sockaddr *)&local, &size) == 0 &&
        (local.sin6_addr.s6_addr[0] & 0xe0) == 0x20;
#ifdef _WIN32
    closesocket(fd);
#else
    close(fd);
#endif
    return usable;
}

bool aurora_route_transport_lost(int termination_code) {
    return termination_code == AURORA_TRANSPORT_LOST;
}

const char *aurora_path_name(aurora_path_kind_t path) {
    switch (path) {
    case AURORA_PATH_DIRECT: return "direct";
    case AURORA_PATH_DERP: return "derp";
    case AURORA_PATH_PEER_RELAY: return "peer-relay";
    default: return "unknown";
    }
}

const char *aurora_tailnet_path_label(aurora_path_kind_t path) {
    switch (path) {
    case AURORA_PATH_DIRECT: return u8"Tailscale \u00b7 P2P";
    case AURORA_PATH_DERP: return u8"Tailscale \u00b7 DERP";
    case AURORA_PATH_PEER_RELAY: return u8"Tailscale \u00b7 Peer Relay";
    default: return "Tailscale";
    }
}

bool aurora_path_expire(aurora_path_history_t *history, int64_t now) {
    if (!history->current || now < history->observed_ms || now - history->observed_ms < AURORA_PATH_EXPIRE_MS)
        return false;
    history->current = history->stable = AURORA_PATH_UNKNOWN;
    history->changed_ms = now;
    return true;
}

bool aurora_path_observe(aurora_path_history_t *history, const char *value, size_t length,
                         int64_t requested, int64_t now) {
    if (requested < 0 || now < requested || (history->seen && requested < history->observed_ms)) return false;
    if (now - requested > AURORA_PATH_REPLY_MS) return aurora_path_expire(history, now);
    aurora_path_kind_t next = AURORA_PATH_UNKNOWN;
    for (int i = AURORA_PATH_DIRECT; value && i <= AURORA_PATH_PEER_RELAY; ++i) {
        const char *name = aurora_path_name((aurora_path_kind_t)i);
        if (length == strlen(name) && !memcmp(value, name, length)) {
            next = (aurora_path_kind_t)i;
            break;
        }
    }
    const bool changed = next != history->current;
    if (!history->seen) history->first = next;
    if (!history->seen || changed || now - history->observed_ms >= AURORA_PATH_EXPIRE_MS) {
        history->changed_ms = now;
        history->stable = AURORA_PATH_UNKNOWN;
    } else {
        history->stable = next;
    }
    history->seen = true;
    history->current = next;
    history->observed_ms = now;
    return changed;
}

int aurora_route_initial(bool lan, bool tailnet, unsigned index) {
    if (lan && index == 0) return AURORA_ROUTE_LAN;
    if (tailnet && index == (unsigned)lan) return AURORA_ROUTE_TAILNET;
    return AURORA_ROUTE_NONE;
}

bool aurora_route_parse(const char *data, size_t size, aurora_route_quality_t *out) {
    static const char prefix[] = "aurora-route/1,";
    const size_t off = sizeof(prefix) - 1;
    if (!data || !out || size < off + 3 || size > off + 7 ||
        memcmp(data, prefix, off) || data[off] < '0' || data[off] > '3' || data[off + 1] != ',') return false;
    int median = 0;
    for (size_t i = off + 2; i < size; ++i) {
        if (data[i] < '0' || data[i] > '9') return false;
        median = median * 10 + data[i] - '0';
    }
    const int checks = data[off] - '0';
    if ((!checks && median) || median > 5000) return false;
    *out = (aurora_route_quality_t){checks, median};
    return true;
}

bool aurora_route_better(aurora_route_quality_t current, aurora_route_quality_t candidate) {
    if (candidate.successfulChecks < 2 || candidate.successfulChecks < current.successfulChecks) return false;
    if (!current.successfulChecks) return true;
    const int relative = current.medianMilliseconds / 5;
    const int improvement = current.medianMilliseconds - candidate.medianMilliseconds;
    return improvement >= (relative > 15 ? relative : 15) ||
        (candidate.successfulChecks > current.successfulChecks && improvement >= 0);
}

bool aurora_route_healthy_lan(aurora_route_quality_t sample) {
    return sample.successfulChecks == 3 && sample.medianMilliseconds <= 50;
}

aurora_route_decision_t aurora_route_compare(aurora_route_quality_t current, aurora_route_quality_t candidate,
    const aurora_route_quality_t *best, bool lan, bool recovering) {
    const bool healthy = lan && aurora_route_healthy_lan(candidate);
    const bool better = aurora_route_better(current, candidate) && (!best || aurora_route_better(*best, candidate));
    return (aurora_route_decision_t){
        (healthy && !aurora_route_better(candidate, current)) || ((!lan || recovering) && better), healthy};
}

aurora_route_plan_t aurora_route_plan_build(aurora_route_kind_t active,
    bool has_tailnet, bool has_public, int cooldown_ms, bool recovery) {
    aurora_route_plan_t plan = {0};
    if (active < AURORA_ROUTE_LAN || active > AURORA_ROUTE_PUBLIC_V6) return plan;
    plan.discover_lan = recovery || active != AURORA_ROUTE_LAN;
    // Schedule regular surveys even after adaptive bitrate has cleared the loss signal.
    // The current/nearby LAN is measured first and ends the survey when healthy.
    plan.try_tailnet = has_tailnet && active != AURORA_ROUTE_TAILNET;
    plan.try_public = has_public;
    plan.enabled = plan.discover_lan || plan.try_tailnet || plan.try_public;
    if (plan.enabled && !recovery) plan.delay_ms = cooldown_ms > AURORA_ROUTE_RECHECK_MS ? cooldown_ms : AURORA_ROUTE_RECHECK_MS;
    return plan;
}

aurora_route_decision_t aurora_route_consider(aurora_route_survey_t *survey,
    aurora_route_quality_t sample, bool lan) {
    const aurora_route_decision_t choice = aurora_route_compare(survey->current, sample,
        survey->has_best ? &survey->best : NULL, lan, survey->recovering);
    if (choice.prefer) {
        survey->best = sample;
        survey->has_best = true;
    }
    return choice;
}

aurora_route_quality_t aurora_route_measure(const int32_t times[3]) {
    int sorted[3], n = 0;
    for (int i = 0; i < 3; ++i) {
        if (times[i] < 0 || times[i] > 5000) continue;
        int at = n++;
        while (at && sorted[at - 1] > times[i]) {
            sorted[at] = sorted[at - 1];
            --at;
        }
        sorted[at] = times[i];
    }
    const int median = n ? (sorted[(n - 1) / 2] + sorted[n / 2]) / 2 : 0;
    return (aurora_route_quality_t){n, median};
}

int aurora_route_check_flags(int active, bool has_tailnet, bool has_public,
    bool network_changed, int64_t since_last_ms, bool recovery, bool cooling) {
    if (since_last_ms < 0) return 0;
    if (!recovery && !network_changed &&
        (since_last_ms < AURORA_ROUTE_RECHECK_MS ||
         (cooling && since_last_ms < AURORA_ROUTE_COOLDOWN_MS))) return 0;
    const aurora_route_plan_t plan = aurora_route_plan_build((aurora_route_kind_t)active,
        has_tailnet, has_public, 0, recovery);
    // After a subnet change the active LAN address itself can be stale.
    return ((plan.discover_lan || (network_changed && active == AURORA_ROUTE_LAN)) ? AURORA_CHECK_LAN : 0) | (plan.try_tailnet ? AURORA_CHECK_TAILNET : 0) |
           (plan.try_public ? AURORA_CHECK_PUBLIC : 0);
}

int aurora_route_pick(const int32_t *samples, size_t count, bool recovering) {
    if (!samples || !count || count > AURORA_ROUTE_SAMPLE_LIMIT) return 0;
    aurora_route_survey_t survey = {.recovering = recovering};
    if (!recovering) survey.current = aurora_route_measure(samples + 1);
    if (!recovering && samples[0] == AURORA_ROUTE_LAN && aurora_route_healthy_lan(survey.current)) return -1;
    int index = 0;
    for (size_t i = 1; i < count; ++i) {
        const int32_t *row = samples + i * 4;
        if (row[0] < AURORA_ROUTE_LAN || row[0] > AURORA_ROUTE_PUBLIC_V6) continue;
        const aurora_route_decision_t choice = aurora_route_consider(
            &survey, aurora_route_measure(row + 1), row[0] == AURORA_ROUTE_LAN);
        if (choice.prefer) index = (int)i;
        if (choice.stop_comparison) return -(index + 1);
    }
    return index;
}

// Legacy mobile entry points consume the same three-check samples as desktop.
// Missing measurements cannot outrank an authenticated, measured candidate.
static bool route_sample(const aurora_route_candidate_t *c, aurora_route_quality_t *out) {
    if (!c || !c->reachable || !c->cert_verified || c->kind < AURORA_ROUTE_LAN ||
        c->kind > AURORA_ROUTE_PUBLIC_V6 || c->loss_percent >= 50 || c->median_rtt_ms > 5000 ||
        c->probe_successes < 2) return false;
    *out = (aurora_route_quality_t){c->probe_successes > 3 ? 3 : c->probe_successes, (int)c->median_rtt_ms};
    return true;
}

int aurora_route_select_best(const aurora_route_candidate_t *candidates, size_t count) {
    if (!candidates || count > INT32_MAX) return -1;
    int best = -1;
    aurora_route_quality_t current = {0};
    bool local = false;
    for (size_t i = 0; i < count; ++i) {
        aurora_route_quality_t candidate;
        if (!route_sample(&candidates[i], &candidate)) continue;
        const bool lan = candidates[i].kind == AURORA_ROUTE_LAN;
        const bool healthy = aurora_route_compare(current, candidate, NULL, lan, true).stop_comparison;
        if (best < 0 || (healthy && !local) ||
            (healthy == local && aurora_route_better(current, candidate))) {
            best = (int)i;
            current = candidate;
            local = healthy;
        }
    }
    return best;
}

bool aurora_route_should_migrate(const aurora_route_candidate_t *active,
    const aurora_route_candidate_t *challenger, bool allows_replacement) {
    aurora_route_quality_t current = {0}, candidate;
    if (!allows_replacement || !route_sample(challenger, &candidate)) return false;
    if (!active || !active->reachable) return true;
    route_sample(active, &current);
    const bool returning = active->kind != AURORA_ROUTE_LAN && challenger->kind == AURORA_ROUTE_LAN;
    if (active->kind == AURORA_ROUTE_LAN && aurora_route_healthy_lan(current)) return false;
    return aurora_route_compare(current, candidate, NULL, returning, false).prefer;
}
