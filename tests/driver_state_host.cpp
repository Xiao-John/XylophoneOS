// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "driver_state.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <initializer_list>

namespace {
using namespace xos;
using namespace xos::driver;

process_status exited(u64 pid, i64 code = 0) {
    return {1, process_outcome::exited, pid, code, 0, 0, 0};
}

void check_reservations() {
    manager drivers{};
    auto& net = drivers.net;
    auto& pcm = drivers.pcm;
    auto& probe = drivers.probe;
    assert(!drivers.find(0) && !net.active());
    assert(!net.begin_stop() && !net.started(4));
    assert(!drivers.begin(net, 0, "raw") && !drivers.begin(net, 65537, "stack"));
    assert(drivers.begin(net, 41, "stack"));
    assert(net.active() && net.state == phase::preparing && net.attempt == 1);
    assert(!drivers.begin(net, 42, "raw") && !drivers.begin(pcm, 41, "output"));
    assert(!drivers.begin(probe, 41, "probe"));
    assert(!net.started(0) && net.started(9) && !net.started(10));
    assert(net.state == phase::starting && drivers.find(9) == &net);
    assert(drivers.begin(pcm, 57, "output") && pcm.started(10));
    assert(drivers.begin(probe, 42, "probe") && probe.started(11));
    assert(pcm.attempt == 2 && probe.attempt == 3);
    assert(drivers.collect(11, probe.attempt, exited(11, 3)));
    assert(!probe.active() && probe.state == phase::failed && probe.status.code == 3);
    assert(drivers.find(10) == &pcm && drivers.find(9) == &net);
    assert(drivers.begin(probe, 65536, "probe_dns"));
    assert(probe.previous.attempt == 3 && probe.previous.status.pid == 11);
    probe.failed("grant", -3);
    assert(probe.state == phase::failed && !probe.pid && !probe.active());
    drivers.last_attempt = ~u64{0} - 1;
    assert(drivers.begin(probe, 1, "probe"));
    probe.failed("spawn", -2);
    assert(!drivers.begin(probe, 1, "probe") && probe.attempt == ~u64{0});
}

void check_observation_and_stop() {
    manager drivers{};
    auto& pcm = drivers.pcm;
    assert(drivers.begin(pcm, 57, "output") && pcm.started(13));
    pcm.checked(0, 700);
    assert(pcm.state == phase::ready && pcm.last_success_ns == 700);
    pcm.checked(-6, 710);
    assert(pcm.state == phase::uncertain && pcm.result == -6);
    assert(pcm.last_success_ns == 700 && pcm.can_check());
    pcm.checked(0, 720);
    assert(pcm.state == phase::ready && !pcm.result && pcm.last_success_ns == 720);
    assert(pcm.begin_stop() && !pcm.can_check() && !pcm.begin_stop());
    pcm.stop_rejected("connect", -4);
    assert(!pcm.stop_pending && pcm.can_check() && pcm.begin_stop());
    pcm.uncertain("stop_reply", -9);
    pcm.uncertain("wait", -2);
    pcm.checked(0, 730);
    assert(pcm.state == phase::uncertain && pcm.stop_pending && !pcm.begin_stop());
    assert(pcm.last_success_ns == 720 && pcm.result == -9 && !strcmp(pcm.stage, "stop_reply"));
    assert(!drivers.begin(pcm, 57, "output") && !drivers.begin(drivers.net, 57, "raw"));
    const u64 first = pcm.attempt;
    assert(drivers.collect(13, first, exited(13)));
    assert(!pcm.pid && !pcm.active() && pcm.stop_pending && pcm.status.pid == 13);
    assert(!drivers.collect(13, first, exited(13)));
    assert(drivers.begin(pcm, 57, "output") && pcm.started(13));
    assert(pcm.previous.stop_pending && pcm.previous.result == -9);
    assert(!pcm.stop_pending && !pcm.last_success_ns && !pcm.status.pid);
    assert(!drivers.collect(13, first, exited(13)));
    assert(!drivers.collect(13, pcm.attempt, exited(999)));
    assert(pcm.begin_stop());
    pcm.stop_acknowledged();
    assert(pcm.stop_accepted && !pcm.stop_pending && !pcm.can_check());
    pcm.uncertain("wait", -7);
    assert(!pcm.begin_stop() && !pcm.can_check());
    assert(drivers.collect(13, pcm.attempt, exited(13)));
    assert(pcm.state == phase::exited && !pcm.active());
}

void check_rollback_and_exit() {
    manager drivers{};
    auto& net = drivers.net;
    for (const auto* where : {"image", "grant", "channel", "spawn"}) {
        assert(drivers.begin(net, 41, "stack"));
        net.failed(where, -3);
        assert(net.state == phase::failed && net.result == -3 && !strcmp(net.stage, where));
    }
    assert(drivers.begin(net, 41, "raw") && net.started(27));
    net.checked(0, 100);
    process_status fault{1, process_outcome::faulted, 27, 0, 14, 4096, 123};
    assert(drivers.collect(27, net.attempt, fault));
    assert(net.state == phase::failed && net.status.vector == 14 && net.status.address == 4096);
    assert(drivers.begin(net, 41, "raw") && net.started(28));
    net.cleanup_pending = true;
    net.uncertain("bootstrap", -5);
    net.uncertain("revoke", -6);
    assert(!net.begin_stop() && !net.can_check() && net.result == -5);
    process_status killed{1, process_outcome::killed, 28, -9, 0, 0, 0};
    assert(drivers.collect(28, net.attempt, killed));
    assert(net.active() && !net.pid && net.status.code == -9 && !strcmp(net.stage, "bootstrap"));
    assert(!drivers.begin(net, 41, "raw") && !drivers.begin(drivers.probe, 41, "probe"));
    assert(drivers.begin(drivers.pcm, 57, "output"));
    drivers.pcm.cleanup_pending = true;
    drivers.pcm.failed("channel", -3);
    assert(drivers.pcm.active() && drivers.pcm.state == phase::uncertain);
}
} // namespace

int main() {
    check_reservations();
    check_observation_and_stop();
    check_rollback_and_exit();
    puts("driver_state_host: reservations, stop uncertainty, rollback and exit identity passed");
}
