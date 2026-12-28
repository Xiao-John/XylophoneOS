// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Exercise the real editor on an offscreen Qt host with the production Files
// service and a private FatFs image. Replace only the guest plugin and IPC.
#include <QtCore/QtPlugin>
#include <QtTest/QTest>
#undef Q_IMPORT_PLUGIN
#define Q_IMPORT_PLUGIN(plugin)
#define XOS_RESIDENT_APP 1
#define main notes_application_main
#include "../../../src/ports/qt6/editor/main.cpp"
#undef main

extern "C" void identity_service_mount(const char*);
extern "C" void identity_service_request(const xos::file::request*, xos::file::response*);
extern "C" void identity_service_finished();
extern int write_fail_nth, write_calls, read_fault_after;

namespace {
using namespace xos_editor::picker;
using xos::file::op;
xos::file::response response;
static op lost_reply{};
static bool intercept_name = false;
static bool lose_final_sync = false;
static int open_handles = 0;
static int publications = 0;

void check(bool condition, const char* context) {
    if (!condition) {
        std::fprintf(stderr, "FAIL %s\n", context);
        std::exit(1);
    }
}

void create(client& files, const QString& path, const QByteArray& bytes) {
    check(!files.replace(path.toUtf8().constData(), bytes.constData(), bytes.size()), "seed file");
}
}

namespace xos::sdk {
u16 target_elf_machine() { return 62; }
i64 syscall(u64 number, u64 first, u64 second, u64 third) {
    if (number == 6) return 10;
    if (number == sys_ipc_handles) {
        auto* handles = reinterpret_cast<u32*>(first);
        handles[0] = 100;
        handles[1] = 101;
        return 0;
    }
    if (number == 4) {
        check(first == 100 && third == sizeof(file::request), "send endpoint");
        const auto& request = *reinterpret_cast<const file::request*>(second);
        const auto action = static_cast<file::op>(request.operation);
        if (action == file::op::rename_noreplace) {
            ++publications;
            if (intercept_name) {
                intercept_name = false;
                file::client other{};
                check(other.init(), "racing writer init");
                create(other, QString::fromUtf8(reinterpret_cast<const char*>(request.data)), "other");
            }
        }
        identity_service_request(&request, &response);
        if (!response.status_code) {
            if (action == file::op::open) ++open_handles;
            if (action == file::op::close) --open_handles;
            if (action == file::op::rename_noreplace && lose_final_sync) {
                lose_final_sync = false;
                lost_reply = file::op::sync;
            }
            if (action == lost_reply) {
                response.status_code = static_cast<i32>(file::status::io);
                lost_reply = {};
            }
        }
        return 0;
    }
    if (number == 5) {
        check(first == 101 && third == sizeof(response), "receive endpoint");
        std::memcpy(reinterpret_cast<void*>(second), &response, sizeof(response));
        return sizeof(response);
    }
    if (number == sys_process_guard || number == sys_handle_close || number == 3) return 0;
    if (number == sys_clock_monotonic) return 1;
    return process_error_invalid;
}
}

#include "picker_cases.hpp"

int main(int argc, char** argv) {
    check(argc == 3, "provide a disk and --windowed");
    identity_service_mount(argv[1]);
    QApplication app(argc, argv);
    aurora::initialize(app);
    QFont font(QStringLiteral("DejaVu Sans"));
    font.setPixelSize(16);
    app.setFont(font);
    client files{};
    check(files.init(), "init");
    listing result;
    check(!scan({}, result).isEmpty(), "missing home");
    first_login(files);
    check(scan({}, result).isEmpty(), "home scan");
    passed("first_login_and_retry");
    storage_tests(files, result.current);
    ui_tests(files, result.current);
    identity_service_finished();
    std::printf("PASS Notes picker Qt %s\n", qVersion());
}
