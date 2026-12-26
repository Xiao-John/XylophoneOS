// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Actual terminal receive worker, UART driver and mixed-wait SDK. Replace only
// native kernel traps and port IO; deterministic check/arm interleavings.
#define F25_MIXED_WAIT_NO_MAIN
#include "f25_mixed_wait_host.cpp"
#include "../../src/user/services/terminal.cpp"

namespace uart_model {
using model::need;
u64 token = 700, sequence = 0;
bool live = false, pending = false, authorized = true;
u8 line_control = 0, interrupt_enable = 0;
unsigned acknowledges = 0, closures = 0, fifo_reads = 0;
std::vector<u8> fifo;
std::function<void()> after_ack;

i64 trap(u64 number, u64 first, u64 second, u64 third) {
    if (number == sys_wake_word) return 0;
    if (number == sys_channel && first == static_cast<u64>(channel_action::close)) return 0;
    need(number == sys_irq_event, "terminal uses only native IRQ/wake and mixed-wait traps");
    const auto action = static_cast<irq_event_action>(first);
    if (action == irq_event_action::bind) {
        need(second == pio_resource_com1 && !third, "UART binds its existing authorized resource");
        if (!authorized) return process_error_denied;
        if (live) return process_error_state;
        live = true; pending = false; sequence = 0; return static_cast<i64>(token);
    }
    if (!live || second != token || !authorized) return process_error_denied;
    if (action == irq_event_action::wait) {
        need(!third, "legacy adapter observes IRQ with an immediate native query");
        return pending ? static_cast<i64>(sequence) : process_error_would_block;
    }
    if (action == irq_event_action::ack) {
        need(pending && third == sequence, "ACK matches the exact outstanding IRQ sequence");
        need(fifo.empty() && interrupt_enable == 5, "real UART drains cause and disables THRE before ACK");
        ++acknowledges; pending = false;
        if (after_ack) { auto callback = std::move(after_ack); after_ack = {}; callback(); }
        return 0;
    }
    need(action == irq_event_action::close && !third, "only explicit UART shutdown retires IRQ");
    need(!interrupt_enable, "real UART disables interrupt generation before close");
    ++closures; live = pending = false; return 0;
}
void reset() {
    model::reset(); model::extra_trap = trap;
    token += 1; sequence = 0; live = pending = false; authorized = true;
    acknowledges = closures = fifo_reads = 0; line_control = interrupt_enable = 0;
    fifo.clear(); after_ack = {};
    __atomic_store_n(&stopping, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&input_ready, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&worker_error, i64{0}, __ATOMIC_RELEASE);
    receive_wait_id = receive_irq_registration = 0;
}
void publish(u8 byte) {
    need(live && !pending, "one masked outstanding UART IRQ");
    fifo.push_back(byte); pending = true; ++sequence;
}
void open_worker() {
    need(!device.start(), "start actual UART driver");
    need(!receive_wait.open() && !receive_wait.add_irq_event(device.token(), receive_irq_registration),
         "register real terminal worker's authorized IRQ source");
}
void close_worker(bool already_closed = false) {
    need(!receive_wait.close(), "worker collected terminal and closed private wait resources");
    if (!already_closed) need(!device.close(), "UART owner closes its borrowed event after worker stops");
}
}

extern "C" xos::u8 xos_uart_test_read_port(xos::u16 port) {
    using namespace uart_model;
    if (port == 0x3fd) return static_cast<u8>(0x60 | (fifo.empty() ? 0 : 1));
    need(port == 0x3f8 && !(line_control & 0x80) && !fifo.empty(), "real UART reads an available FIFO byte");
    const u8 value = fifo.front(); fifo.erase(fifo.begin()); ++fifo_reads; return value;
}
extern "C" void xos_uart_test_write_port(xos::u16 port, xos::u8 value) {
    using namespace uart_model;
    need(port >= 0x3f8 && port <= 0x3ff, "UART stays in its authorized port range");
    if (port == 0x3fb) line_control = value;
    else if (port == 0x3f9 && !(line_control & 0x80)) interrupt_enable = value;
}

int main() {
    using namespace uart_model;
    {
        reset(); open_worker();
        model::on_block = [] { publish('U'); };
        after_ack = [] { model::on_block = [] { need(!stop_receive_worker(), "explicit terminal shutdown cancellation"); }; };
        need(!receive_worker(nullptr), "actual receive worker consumes IRQ then observes shutdown");
        need(acknowledges == 1 && fifo_reads == 1 && closures == 0 && !receive_wait_id && !worker_error,
             "successful cancellation stops worker before device closure");
        u8 byte = 0;
        need(device.read(&byte, 1) == 1 && byte == 'U' && input_ready,
             "real driver preserved byte in terminal's software input queue");
        close_worker(); need(closures == 1, "one owner close after successful wait shutdown");
    }
    {
        reset(); open_worker();
        model::on_block = [] {
            publish('C');
            need(!stop_receive_worker(), "cancel races newly published UART IRQ");
        };
        need(!receive_worker(nullptr) && !acknowledges && !fifo_reads && pending && fifo.size() == 1,
             "cancelled terminal worker never consumes or ACKs the pending device source");
        close_worker();
    }
    {
        reset(); open_worker();
        need(!stop_receive_worker() && !receive_worker(nullptr) && model::deadlines.empty(),
             "shutdown before first wait publication cannot leave an infinite wait");
        close_worker();
    }
    {
        reset(); open_worker();
        model::on_block = [] {
            model::fail_signal = true;
            need(stop_receive_worker() == static_cast<i64>(ipc_v1_error::closed),
                 "failed cancellation wake is a real shutdown error");
        };
        need(!receive_worker(nullptr) && closures == 1 && !live && !receive_wait_id,
             "failed wake falls back to token retirement and bounded recheck");
        close_worker(true);
    }
    {
        reset(); need(!device.start(), "source-only legacy admission");
        mw::context wait; need(!wait.open(), "legacy source context open");
        u64 source = 0, id = 0;
        need(wait.add_irq_event(token + 1, source) == process_error_denied && !source,
             "foreign or stale token creates no registration");
        need(!wait.add_irq_event(token, source), "native owner admits correct legacy token");
        publish('B'); need(!wait.start(mw::immediate, id), "legacy output-full start");
        auto answer = wait.wait(id, nullptr, 0);
        need(answer.state == mw::outcome::output_full && answer.required == 1 && !acknowledges && !fifo_reads,
             "output backpressure preserves original legacy event");
        need(!wait.start(mw::immediate, id), "legacy retry start");
        mw::event event{}; answer = wait.wait(id, &event, 1);
        need(answer.state == mw::outcome::ready && event.registration == source &&
             event.kind == mw::event_kind::irq_event && event.value == sequence,
             "legacy event retains token registration and sequence");
        need(!device.service_irq(event.value) && acknowledges == 1, "existing owner explicitly services and ACKs");
        u8 byte = 0; need(device.read(&byte, 1) == 1 && byte == 'B', "source-only byte retained");
        need(!device.close() && !wait.start(mw::immediate, id), "legacy owner closes independently");
        answer = wait.wait(id, &event, 1);
        need(answer.state == mw::outcome::ready && event.kind == mw::event_kind::closed && event.registration == source,
             "retired legacy token reports closed for old registration");
        need(!wait.close(), "source-only cleanup");
    }
    model::reset();
    std::printf("PASS F25 terminal IRQ consumer: %u assertions; actual worker/driver, source-preserving cancellation, ACK and shutdown lifecycle\n",
                model::checks);
}
