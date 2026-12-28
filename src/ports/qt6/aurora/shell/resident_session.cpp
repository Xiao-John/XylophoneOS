// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "../../../aurora_desktop/session_client.hpp"
#include <xos/interactium_abi.hpp>
#include "resident_session.h"
#include "session_notifications.h"
#include "background.h"
#include "docker.h"
#include <QApplication>
#include <QLabel>
#include <QMenu>
#include <QPointer>
#include <QShortcut>
#include <QTimer>
#include <QToolButton>
#include <cstdio>
#include <list>

namespace mobius {
using namespace xos::interactium;
xos::i64 application_windows(QWindow*, xos::u64, xos::u64, application_windows_reply&);
xos::i64 manage_window(QWindow*, xos::u64, xos::u64, xos::u64, window_action);

namespace {
struct application {
    QString name;
    QByteArray id;
    bool packaged = false;
    QImage icon{};
    QString key() const { return packaged ? QStringLiteral("xpk/") + QString::fromLatin1(id) : name; }
    session::record identity{};
    xos::u64 selected = 0;
};

class resident_session final : public QObject {
    Background& desktop;
    Docker& dock;
    session::client& runtime;
    std::list<application> apps{{"Aurora Notes", "xos.notes"}, {"Qt Demo", "friends.qt_demo"}};
    QLabel notice;
    session_notifications notifications;
    session::record inspecting{};
    QTimer expiry, poll;
    QPointer<QMenu> menu;
    bool refresh = false;
    bool reconciling = false;
    bool listing = false;
    application* queued = nullptr;
    application* launching = nullptr;

    void inform(const QString& text) {
        const bool compact = desktop.width() < 620;
        const int room = compact ? desktop.width() - 52 : notifications.x() - 54;
        notice.setText(notice.fontMetrics().elidedText(text, Qt::ElideRight, qMax(1, room)));
        notice.adjustSize();
        notice.move(10, qMax(0, desktop.height() - (compact ? 138 : 91)));
        notice.raise();
        notice.show();
        expiry.start(3600);
        std::printf("MU2_NOTICE %s\n", qPrintable(text));
    }
    void marker(application& app, Docker::ApplicationState state) {
        dock.setApplicationState(app.key(), state);
    }
    void bind_button(application& app, QToolButton* button) {
        if (!button) qFatal("Missing resident Dock button");
        button->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(button, &QWidget::customContextMenuRequested, this, [this, &app] { actions(app); });
    }
    void inspect(session::record source) {
        if (!runtime.request(session::operation::query_request, nullptr, source.request_id)) {
            inform("The session is busy. Try again.");
            return;
        }
        inspecting = source;
        std::printf("MU5_QUERY id=%s request=%llu\n", source.app_id, (unsigned long long)source.request_id);
    }
    void reveal(const session::response& reply) {
        const auto source = inspecting;
        inspecting = {};
        for (auto& app : apps) {
            if (!notifications.permits(source, reply, app.identity)) continue;
            std::printf("MU5_VERIFIED id=%s request=%llu pid=%llu generation=%llu\n", source.app_id,
                        (unsigned long long)source.request_id, (unsigned long long)source.pid,
                        (unsigned long long)source.generation);
            if (present(app)) notifications.dismiss(source);
            return;
        }
        // Dismissal, expiry, exit or replacement cancels an in-flight action.
        // A fresh snapshot reconciles the Dock without starting another app.
        refresh = true;
        std::printf("MU5_STALE id=%s request=%llu\n", source.app_id, (unsigned long long)source.request_id);
    }
    void accept(application& app, const session::record& record) {
        if (record.request_id < app.identity.request_id) return;
        if (record.request_id == app.identity.request_id &&
            (app.identity.phase != session::state::running || record.phase != session::state::exited ||
             !notification_queue::same_instance(app.identity, record))) return;
        if (record.phase == session::state::running) {
            app.selected = 0;
            if (app.packaged)
                bind_button(app, dock.add_package(QString::fromLatin1(app.id), app.name, app.icon));
            marker(app, Docker::ApplicationState::Running);
            std::printf("MU2_RUNNING id=%s pid=%llu generation=%llu\n", app.id.constData(),
                        (unsigned long long)record.pid, (unsigned long long)record.generation);
            app.identity = record;
            notifications.post(record);
        } else if (record.phase == session::state::exited || record.phase == session::state::failed) {
            // A missing snapshot entry is not a process exit receipt.
            if (record.phase == session::state::exited && !record.outcome)
                notifications.dismiss(app.identity);
            else
                notifications.post(record);
            app.identity = record;
            app.selected = 0;
            marker(app, Docker::ApplicationState::Closed);
            if (app.packaged) dock.remove_package(QString::fromLatin1(app.id));
            if (menu && menu->property("application").toString() == QString::fromLatin1(app.id)) menu->close();
            std::printf("MU2_EXIT id=%s outcome=%u\n", app.id.constData(), record.outcome);
        }
    }
    void tick() {
        notifications.advance();
        if (!runtime.busy()) {
            if (refresh) {
                listing = runtime.request(session::operation::list_running);
                refresh = !listing;
            } else if (queued) {
                auto* next = queued;
                queued = nullptr;
                open(*next);
            }
        }
        session::response reply{};
        session::u64 reconcile = 0;
        const auto rc = runtime.poll(reply, reconcile);
        if (!rc) return;
        if (rc < 0) {
            inspecting = {};
            listing = false;
            if (!runtime.connected()) {
                poll.stop();
                std::printf("MU2_DISCONNECTED\n");
                qApp->exit(1);
                return;
            }
            // A submitted launch may already have run. Only query its ID.
            if (reconcile && runtime.request(session::operation::query_request, nullptr, reconcile)) {
                reconciling = true;
                inform("Checking whether the application opened");
                return;
            }
            inform(reconciling || reconcile ? "Launch outcome unknown" : "Session request expired");
            reconciling = false;
            launching = nullptr;
            refresh = true;
            return;
        }
        const bool event = reply.action == session::operation::application_event;
        const bool snapshot = reply.action == session::operation::running_snapshot;
        if (!event) {
            listing = reconciling = false;
            launching = nullptr;
            if (inspecting.request_id) {
                reveal(reply);
                return;
            }
        }
        if (reply.result != session::error::ok) {
            if (!snapshot) refresh = true;
            if (reply.count == 1 && reply.records[0].phase == session::state::failed &&
                reply.records[0].detail == session::i64(reply.result))
                for (auto& app : apps)
                    if (session::same_text(app.id.constData(), reply.records[0].app_id))
                        accept(app, reply.records[0]);
            inform(reply.result == session::error::denied ? "Application permission denied" :
                   reply.result == session::error::resources ? "Session capacity reached" :
                   reply.result == session::error::not_found ? "Application or request not found" :
                   "Session request failed");
            return;
        }
        for (auto& app : apps) {
            bool found = false;
            for (session::u32 i = 0; i < reply.count; ++i) {
                if (!session::same_text(app.id.constData(), reply.records[i].app_id)) continue;
                accept(app, reply.records[i]);
                found = true;
            }
            if (snapshot && !found && app.identity.phase == session::state::running) {
                auto gone = app.identity;
                gone.phase = session::state::exited;
                accept(app, gone);
            }
        }
    }
    bool windows(application& app, application_windows_reply& result) {
        if (app.identity.phase != session::state::running) return false;
        const auto rc = application_windows(desktop.windowHandle(), app.identity.pid, app.identity.generation, result);
        if (rc || !result.count) {
            refresh = true;
            inform(app.name + " has no available window yet");
            return false;
        }
        bool any_visible = false;
        for (session::u32 i = 0; i < result.count; ++i)
            any_visible |= (result.windows[i].flags & window_visible) != 0;
        marker(app, any_visible ? Docker::ApplicationState::Running : Docker::ApplicationState::Minimized);
        return true;
    }
    bool manage(application& app, session::record owner, xos::u64 object, window_action action) {
        if (!notification_queue::same_running(app.identity, owner)) return false;
        const auto rc = manage_window(desktop.windowHandle(), object, owner.pid, owner.generation, action);
        std::printf("MU2_ACTION id=%s object=%llu action=%u result=%lld\n", app.id.constData(),
                    (unsigned long long)object, unsigned(action), (long long)rc);
        if (rc) {
            inform("The window is no longer available");
            refresh = true;
            return false;
        }
        app.selected = object;
        if (action == window_action::minimize) {
            application_windows_reply after{};
            windows(app, after);
        } else if (action != window_action::request_close) {
            marker(app, Docker::ApplicationState::Running);
        }
        return true;
    }
    void open(application& app) {
        if (app.identity.phase != session::state::running) {
            if (listing && !queued) {
                queued = &app;
                return;
            }
            if (runtime.busy() || launching || !runtime.request(session::operation::launch, app.id.constData())) {
                inform("Waiting for the previous launch");
                return;
            }
            launching = &app;
            inform("Opening " + app.name);
            return;
        }
        present(app);
    }
    bool present(application& app) {
        application_windows_reply result{};
        if (!windows(app, result)) return false;
        session::u32 start = 0;
        for (session::u32 i = 0; i < result.count; ++i)
            if (result.windows[i].object == app.selected) start = (i + 1) % result.count;
        for (session::u32 i = 0; i < result.count; ++i) {
            const auto& entry = result.windows[(start + i) % result.count];
            if (!(entry.flags & (window_visible | window_minimized))) continue;
            return manage(app, app.identity, entry.object, (entry.flags & window_minimized) ?
                          window_action::restore : window_action::activate);
        }
        inform("All windows are hidden by the application");
        return false;
    }
    void actions(application& app) {
        if (app.identity.phase != session::state::running) {
            open(app);
            return;
        }
        application_windows_reply list{};
        if (!windows(app, list)) return;
        if (menu) menu->close();
        auto* popup = new QMenu(&desktop);
        menu = popup;
        popup->setProperty("application", QString::fromLatin1(app.id));
        popup->setAttribute(Qt::WA_DeleteOnClose);
        connect(popup, &QMenu::aboutToHide, popup, &QObject::deleteLater);
        popup->setStyleSheet("QMenu{background:#f4f6fb;color:#1d283d;border:1px solid #a0acbf;"
                             "padding:5px;} QMenu::item{padding:6px 17px;}"
                             "QMenu::item:selected{background:#215dc1;color:white;}");
        const auto owner = app.identity;
        for (session::u32 i = 0; i < list.count; ++i) {
            const auto entry = list.windows[i];
            if (!(entry.flags & (window_visible | window_minimized))) continue;
            const auto suffix = list.count == 1 ? QString() : QString("  ·  %1").arg(i + 1);
            auto add = [&, entry](const QString& text, window_action action) {
                auto* item = popup->addAction(text + suffix);
                item->setData(unsigned(action));
                connect(item, &QAction::triggered, this, [this, &app, owner, entry, action] {
                    manage(app, owner, entry.object, action);
                });
            };
            if (entry.flags & window_minimized) add("Restore", window_action::restore);
            else {
                add("Bring to front", window_action::activate);
                add("Minimize", window_action::minimize);
                if (entry.flags & window_accepts_close) add("Close window", window_action::request_close);
            }
        }
        if (popup->isEmpty()) {
            delete popup;
            inform("All windows are hidden by the application");
            return;
        }
        const auto icon = dock.applicationIconGeometry(app.key());
        const auto size = popup->sizeHint();
        popup->popup({qBound(0, icon.center().x() - size.width()/2, qMax(0, desktop.width() - size.width())),
                      qMax(0, icon.top() - size.height() - 8)});
        for (auto* item : popup->actions()) {
            const auto at = popup->mapToGlobal(popup->actionGeometry(item).center());
            std::printf("MU2_MENU id=%s action=%u xy=%d,%d\n", app.id.constData(), item->data().toUInt(), at.x(), at.y());
        }
    }
public:
    resident_session(Background& background, Docker& docker, session::client& client)
        : QObject(&background), desktop(background), dock(docker), runtime(client), notice(&background),
          notifications(background, session::clock_ns, [this](session::record source) { inspect(source); }) {
        connect(qApp, &QCoreApplication::aboutToQuit, this, [this] {
            poll.stop();
            inspecting = {};
            notifications.clear();
        });
        notice.setTextFormat(Qt::PlainText);
        notice.setStyleSheet("QLabel{background:#17243c;color:white;padding:5px 14px;border-radius:12px;}");
        notice.setAttribute(Qt::WA_TransparentForMouseEvents);
        notice.hide();
        expiry.setSingleShot(true);
        connect(&expiry, &QTimer::timeout, &notice, &QLabel::hide);
        connect(&desktop, &Background::external_application_requested, this, [this](const QString& name) {
            if (name == "Log out") qApp->quit();
            for (auto& app : apps) if (name == app.key()) open(app);
        });
        connect(&desktop, &Background::package_requested, this,
                [this](const QString& id, const QString& label, const QImage& icon) {
            const auto bytes = id.toLatin1();
            if (!session::valid_text(bytes.constData())) return;
            for (auto& app : apps) {
                if (app.id != bytes) continue;
                if (app.packaged) {
                    app.name = label;
                    app.icon = icon;
                    open(app);
                }
                return;
            }
            // Up to sixteen distinct approved package IDs. Node addresses are
            // stable across later selections, including during open menus.
            if (apps.size() >= 18) {
                inform("Application catalogue limit reached");
                return;
            }
            apps.push_back({label, bytes, true, icon});
            open(apps.back());
        });
        auto* logout = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Q), &desktop);
        connect(logout, &QShortcut::activated, qApp, &QApplication::quit);
        for (auto& app : apps) {
            bind_button(app, dock.findChild<QToolButton*>(app.key()));
        }
        connect(&poll, &QTimer::timeout, this, [this] { tick(); });
        poll.start(100);
        QTimer::singleShot(250, this, [this] {
            for (auto& app : apps) {
                const auto at = dock.applicationIconGeometry(app.key()).center();
                std::printf("MU2_DOCK id=%s xy=%d,%d\n", app.id.constData(), at.x(), at.y());
            }
        });
    }
};
}
void attach_session(Background& desktop, session::client& runtime) {
    auto* dock = desktop.findChild<Docker*>();
    if (!dock) qFatal("Missing resident Dock");
    new resident_session(desktop, *dock, runtime);
}
}
