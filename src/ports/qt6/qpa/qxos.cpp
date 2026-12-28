// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Qt 6.8.3 private QPA API. No framebuffer mapping or application-name privilege.
#include <QtCore/QCoreApplication>
#include <QtCore/QFile>
#include <QtCore/QEvent>
#include <QtCore/QVariant>
#include <QtCore/QMutex>
#include <QtCore/QMutexLocker>
#include <QtCore/QPointer>
#include <QtCore/QThread>
#include <QtGui/QWindow>
#include <QtGui/QScreen>
#include <QtGui/QGuiApplication>
#include <QtGui/QImage>
#include <QtGui/QCursor>
#include <QtGui/QRegion>
#include <qpa/qplatformintegrationplugin.h>
#include <qpa/qplatformintegration.h>
#include <qpa/qplatformscreen.h>
#include <qpa/qplatformcursor.h>
#include <qpa/qplatformwindow.h>
#include <qpa/qplatformbackingstore.h>
#include <qpa/qwindowsysteminterface.h>
#ifdef XOS_QPA_PINYIN
#include <QtGui/QInputMethod>
#include "pinyin_context.hpp"
#endif
#ifdef XOS_QPA_TEXT_CLIPBOARD
#include <qpa/qplatformclipboard.h>
#include <QtCore/QMimeData>
#include <xos/text.hpp>
#endif
#include <private/qfreetypefontdatabase_p.h>
#include "qeventdispatcher_xos_p.h"
#include <xos/interactium_client.hpp>
#include <xos/process_abi.hpp>
#include <xos/sdk.hpp>
#include <xos/thread_core.hpp>
#include <atomic>
#include <memory>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <pthread.h>

namespace {
using WSI = QWindowSystemInterface;
// Compose, rather than fork, the qualified E15 dispatcher. QPA owns only the
// GUI queue drain; all deadlines, posted events and wake words remain in Core.
class gui_dispatcher final : public QAbstractEventDispatcherV2 {
    QEventDispatcherXos core;
public:
    gui_dispatcher() {
        QObject::connect(&core, &QAbstractEventDispatcher::awake, this, &QAbstractEventDispatcher::awake);
        QObject::connect(&core, &QAbstractEventDispatcher::aboutToBlock, this, &QAbstractEventDispatcher::aboutToBlock);
    }
    bool processEvents(QEventLoop::ProcessEventsFlags f) override {
        const bool sent = WSI::sendWindowSystemEvents(f);
        if (sent) f &= ~QEventLoop::WaitForMoreEvents;
        const bool result = core.processEvents(f);
        return WSI::sendWindowSystemEvents(f) || sent || result;
    }
    void registerSocketNotifier(QSocketNotifier *n) override { core.registerSocketNotifier(n); }
    void unregisterSocketNotifier(QSocketNotifier *n) override { core.unregisterSocketNotifier(n); }
    void registerTimer(Qt::TimerId id, Duration d, Qt::TimerType t, QObject *o) override { core.registerTimer(id,d,t,o); }
    bool unregisterTimer(Qt::TimerId id) override { return core.unregisterTimer(id); }
    bool unregisterTimers(QObject *o) override { return core.unregisterTimers(o); }
    QList<TimerInfoV2> timersForObject(QObject *o) const override { return core.timersForObject(o); }
    Duration remainingTime(Qt::TimerId id) const override { return core.remainingTime(id); }
    void wakeUp() override { core.wakeUp(); }
    void interrupt() override { core.interrupt(); }
};
QPoint pointerPosition;
class interactium_connection;
class cursor final : public QPlatformCursor {
    interactium_connection *client_ = nullptr;
public:
    explicit cursor(interactium_connection *client = nullptr) : client_(client) {}
    void changeCursor(QCursor *, QWindow *) override;
    QPoint pos() const override { return pointerPosition; }
};
class screen final : public QPlatformScreen {
    QSize size_;
    mutable ::cursor cursor_;
public:
    screen(xos::u32 width, xos::u32 height, interactium_connection *client) : size_(int(width), int(height)), cursor_(client) {}
    QRect geometry() const override { return QRect(QPoint(0,0),size_); }
    int depth() const override { return 32; }
    QImage::Format format() const override { return QImage::Format_ARGB32_Premultiplied; }
    QString name() const override { return QStringLiteral("XOS Display Service"); }
    QPlatformCursor *cursor() const override { return &cursor_; }
};
class fonts final : public QFreeTypeFontDatabase {
public:
    void populateFontDatabase() override {
        QFile f(QStringLiteral(":/xos/DejaVuSans.ttf"));
        if (!f.open(QIODevice::ReadOnly) || addTTFile(f.readAll(), {}).isEmpty())
            qFatal("XOS QPA: embedded DejaVu font unavailable");
#ifdef XOS_QPA_PINYIN
        QFile hans(QStringLiteral(":/xos/mobius_hans.ttf"));
        if (!hans.open(QIODevice::ReadOnly) || addTTFile(hans.readAll(), {}).isEmpty())
            qFatal("XOS QPA: embedded Mobius Han font unavailable");
#endif
    }
};
Qt::KeyboardModifiers modifiers(xos::u32 m) {
    Qt::KeyboardModifiers r;
    if(m&1) r|=Qt::ShiftModifier;
    if(m&2) r|=Qt::ControlModifier;
    if(m&4) r|=Qt::AltModifier;
    return r;
}
Qt::MouseButtons buttons(xos::u32 m) {
    Qt::MouseButtons r;
    if(m&1) r|=Qt::LeftButton;
    if(m&2) r|=Qt::RightButton;
    if(m&4) r|=Qt::MiddleButton;
    return r;
}
struct Key { int key=0; QString text; };
Key mapKey(xos::u32 code, xos::u32 mods) {
    static const char normal[] = "\0\0331234567890-=\b\tqwertyuiop[]\r\0asdfghjkl;'`\0\\zxcvbnm,./\0*\0 ";
    static const char shifted[] = "\0\033!@#$%^&*()_+\b\tQWERTYUIOP{}\r\0ASDFGHJKL:\"~\0|ZXCVBNM<>?\0*\0 ";
    if(code==42 || code==54) return {Qt::Key_Shift,{}};
    if(code==29 || code==0x11d) return {Qt::Key_Control,{}};
    if(code==56 || code==0x138) return {Qt::Key_Alt,{}};
    if(code==58) return {Qt::Key_CapsLock,{}};
    if(code==0x14b) return {Qt::Key_Left,{}};
    if(code==0x14d) return {Qt::Key_Right,{}};
    if(code==0x148) return {Qt::Key_Up,{}};
    if(code==0x150) return {Qt::Key_Down,{}};
    if(code==0x147) return {Qt::Key_Home,{}};
    if(code==0x14f) return {Qt::Key_End,{}};
    if(code==0x149) return {Qt::Key_PageUp,{}};
    if(code==0x151) return {Qt::Key_PageDown,{}};
    if(code==0x153) return {Qt::Key_Delete,{}};
    if(code>=sizeof(normal)-1) return {};
    const char n=normal[code];
    if(!n) return {};
    if(n==27) return {Qt::Key_Escape,{}};
    if(n=='\b') return {Qt::Key_Backspace,{}};
    if(n=='\t') return {Qt::Key_Tab,QStringLiteral("\t")};
    if(n=='\r') return {Qt::Key_Return,QStringLiteral("\r")};
    bool upper=mods&1;
    if(n>='a' && n<='z' && (mods&8)) upper=!upper;
    const char ch=upper?shifted[code]:n;
    return {n>='a' && n<='z'?n-'a'+'A':int(n),
            (mods&6)?QString():QString(QChar::fromLatin1(ch))};
}
std::atomic<xos::u64> pauseUntil{0};

#ifdef XOS_QPA_TEXT_CLIPBOARD
// Qt calls the platform clipboard synchronously during shortcut processing.
// Keep transfer authority and fetched data within that one GUI delivery.
class text_clipboard final : public QPlatformClipboard {
    xos::interactium::client& transport_;
    QMutex& lock_;
    xos::u64 window_ = 0, sequence_ = 0;
    bool copying_ = false;
    QMimeData incoming_;

    xos::i64 fetch() {
        using namespace xos;
        using namespace xos::interactium;
        QMutexLocker guard(&lock_);
        const auto deadline = thread::clock() + 12000000000ULL;
        clipboard_packet packet;
        QByteArray assembled;
        u32 total = 0, offset = 0;
        do {
            const auto rc = transport_.read_clipboard(window_, sequence_, offset, packet, deadline);
            if (rc) return rc;
            if (!offset) {
                total = packet.part.total;
                assembled.reserve(total);
            } else if (packet.part.total != total) return process_error_invalid;
            const auto count = clipboard_amount(offset, total);
            assembled.append(reinterpret_cast<const char*>(packet.bytes), count);
            offset += count;
        } while (offset < total);
        if (assembled.contains('\0') || !text::valid(assembled.constData(), total)) return process_error_invalid;
        if (total) incoming_.setText(QString::fromUtf8(assembled));
        std::printf("[qpa-clipboard] pasted bytes=%u\n", total);
        return 0;
    }
public:
    text_clipboard(xos::interactium::client& transport, QMutex& lock) : transport_(transport), lock_(lock) {}
    QMimeData* mimeData(QClipboard::Mode mode) override {
        if (mode == QClipboard::Clipboard && window_ && !copying_) return &incoming_;
        return QPlatformClipboard::mimeData(mode);
    }
    void setMimeData(QMimeData* data, QClipboard::Mode mode) override {
        if (mode != QClipboard::Clipboard || !window_ || !copying_) {
            QPlatformClipboard::setMimeData(data, mode);
            return;
        }
        if (data == &incoming_) return;
        std::unique_ptr<QMimeData> owner(data);
        if (data && !data->hasText()) return;
        const QString text = data ? data->text() : QString();
        if (!text.isValidUtf16() || text.size() > xos::interactium::clipboard_limit ||
            text.contains(QChar::Null)) {
            qWarning("XOS QPA: clipboard text is invalid or too large");
            return;
        }
        const auto bytes = text.toUtf8();
        if (bytes.size() > xos::interactium::clipboard_limit) {
            qWarning("XOS QPA: clipboard text is too large");
            return;
        }
        xos::i64 rc;
        {
            QMutexLocker guard(&lock_);
            rc = transport_.write_clipboard(window_, sequence_,
                reinterpret_cast<const xos::u8*>(bytes.constData()), xos::u32(bytes.size()),
                xos::thread::clock() + 12000000000ULL);
        }
        if (rc) {
            qWarning("XOS QPA: clipboard copy failed (%lld)", (long long)rc);
            return;
        }
        std::printf("[qpa-clipboard] copied bytes=%u\n", unsigned(bytes.size()));
        // Qt owns the process-local copy. Other processes receive only UTF-8.
        QPlatformClipboard::setMimeData(owner.release(), mode);
    }
    void shortcut(QWindow* window, xos::u64 object, xos::u64 sequence, ulong time, int key) {
        if (window_) return;
        window_ = object;
        sequence_ = sequence;
        copying_ = key == Qt::Key_C;
        const auto rc = copying_ ? 0 : fetch();
        if (!rc) {
            WSI::handleKeyEvent<WSI::SynchronousDelivery>(window, time, QEvent::KeyPress, key, Qt::ControlModifier);
        } else qWarning("XOS QPA: clipboard paste failed (%lld)", (long long)rc);
        incoming_.clear();
        window_ = sequence_ = 0;
        copying_ = false;
    }
};
#endif

class interactium_connection {
    xos::interactium::client transport_;
    QMutex transaction_;
    xos::u32 capacity_ = 0;
#if defined(XOS_SESSION_APPEARANCE) && !defined(XOS_RESIDENT_SHELL)
    xos::u64 appearance_revision_ = 0;
#endif
    std::unique_ptr<xos::u8[]> packed_;

    static xos::u64 deadline() { return xos::thread::clock() + 5000000000ull; }
    xos::i64 status_call(xos::interactium::message_type type, xos::u64 object,
                         const void* payload, xos::u32 length) {
        QMutexLocker lock(&transaction_);
        return transport_.status(type, object, payload, length, deadline());
    }

public:
#ifdef XOS_QPA_TEXT_CLIPBOARD
    text_clipboard clipboard{transport_, transaction_};
#endif
    ~interactium_connection() {
        QMutexLocker lock(&transaction_);
        if (transport_.shared_buffer_handle()) (void)transport_.release_shared_buffer(deadline());
        if (transport_.session())
            (void)transport_.status(xos::interactium::message_type::disconnect, 0, nullptr, 0, deadline());
    }
    xos::i64 open() {
        using namespace xos;
        using namespace xos::interactium;
        u32 requested = capability_shared_tiles;
#ifdef XOS_SESSION_APPEARANCE
        requested |= capability_appearance;
#endif
#ifdef XOS_QPA_TEXT_CLIPBOARD
        requested |= capability_text_clipboard;
#endif
#ifdef XOS_RESIDENT_SHELL
        requested |= capability_shell_windows | capability_input_state;
#elif defined(XOS_QPA_WINDOW_CONTROL)
        requested |= capability_close_event | capability_input_state;
#endif
        const auto result = transport_.open_named(deadline(), requested);
        if (result) return result;
#ifdef XOS_QPA_WINDOW_CONTROL
        if ((transport_.capabilities() & requested & ~capability_shared_tiles) !=
            (requested & ~capability_shared_tiles)) return process_error_denied;
#endif
        if (transport_.capabilities() & capability_shared_tiles) {
            // Libraries can reserve the top of the arena before Qt starts.
            // Offer up to 1 MiB of placements for this one 64 KiB mapping.
            constexpr u32 placement_count = (1024 * 1024) / shared_buffer_bytes;
            const auto rc = transport_.acquire_shared_buffer(vm_arena_end - shared_buffer_bytes,
                                                             deadline(), placement_count);
            if (rc && (!transport_.session() || (rc != -4 && rc != process_error_resources)))
                return rc;
        }
        capacity_ = transport_.tile_capacity();
        packed_.reset(new u8[capacity_]);
        std::printf("[qpa] upload=%s capacity=%u\n",
                    transport_.shared_buffer_handle() ? "shared" : "copied", capacity_);
        return 0;
    }
    xos::i64 fileCall(xos::interactium::message_type type,xos::u64 id,const void* bytes=nullptr,xos::u32 length=0) {
        return status_call(type,id,bytes,length);
    }
    bool fileDrop(xos::u64 id,xos::interactium::file_drop_payload &drop) {
        using namespace xos;
        using namespace xos::interactium;
        QMutexLocker lock(&transaction_);
        wire_header reply{};
        u32 length = 0;
        const auto rc = transport_.exchange(message_type::file_drop_poll, id, nullptr, 0, nullptr, 0,
                                            reply, &drop, sizeof(drop), length, deadline());
        if (rc) return false;
        if (reply.type == message_type::ack && length == sizeof(status_payload)) return false;
        if (reply.type != message_type::file_drop_poll || length != sizeof(drop) ||
            !drop.serial || !drop.length || drop.length > max_file_offer) {
            transport_.close();
            return false;
        }
        return true;
    }
    // The SDK checks the negotiated screen geometry during hello.
    xos::u32 width() const { return 800; }
    xos::u32 height() const { return 600; }
    xos::i64 create_window(const QRect& geometry, xos::u64& id, bool desktop) {
        using namespace xos;
        using namespace xos::interactium;
        const create_window_payload create{geometry.x(), geometry.y(), u32(geometry.width()),
                                           u32(geometry.height()), desktop?window_role::desktop:window_role::normal, 0, 0};
        QMutexLocker lock(&transaction_);
        return transport_.create(create, id, deadline());
    }
    xos::i64 configure(xos::u64 id, const QRect& geometry, bool visible) {
        const xos::interactium::configure_payload payload{0, geometry.x(), geometry.y(),
            xos::u32(geometry.width()), xos::u32(geometry.height()),
            visible ? xos::interactium::flag_visible : 0u, 0};
        return status_call(xos::interactium::message_type::configure, id, &payload, sizeof(payload));
    }
    xos::i64 focus(xos::u64 id) {
        return status_call(xos::interactium::message_type::focus, id, nullptr, 0);
    }
#ifdef XOS_RESIDENT_SHELL
#ifdef XOS_SESSION_APPEARANCE
    xos::i64 publish_appearance(xos::u64 id, bool daybreak) {
        using scheme = xos::interactium::appearance_scheme;
        QMutexLocker lock(&transaction_);
        return transport_.publish_appearance(id, daybreak ? scheme::daybreak : scheme::midnight, deadline());
    }
#endif
    xos::i64 application_windows(xos::u64 pid, xos::u64 generation,
                                 xos::interactium::application_windows_reply& result) {
        QMutexLocker lock(&transaction_);
        return transport_.application_windows(pid, generation, result, deadline());
    }
    xos::i64 manage_window(xos::u64 object, xos::u64 pid, xos::u64 generation,
                           xos::interactium::window_action action) {
        QMutexLocker lock(&transaction_);
        return transport_.manage_window(object, pid, generation, action, deadline());
    }
#endif
    xos::i64 set_cursor_shape(xos::interactium::cursor_shape shape) {
        const xos::interactium::cursor_shape_payload payload{shape, 0};
        return status_call(xos::interactium::message_type::cursor_shape, 0, &payload, sizeof(payload));
    }
    xos::i64 destroy_window(xos::u64 id) {
        return status_call(xos::interactium::message_type::destroy_window, id, nullptr, 0);
    }
    xos::i64 begin_frame(xos::u64 id, const xos::interactium::frame_payload& frame) {
        return status_call(xos::interactium::message_type::begin_frame, id, &frame, sizeof(frame));
    }
    xos::u32 tile_capacity() const { return capacity_; }
    xos::i64 write_tile(xos::u64 id, const xos::interactium::tile_payload& tile,
                        const QImage& image) {
        using namespace xos;
        // Only the GUI thread prepares pixels. Serialize the shared upload
        // and its acknowledgement against the input thread's channel traffic.
        const u32 row_bytes = tile.width * 4;
        const u8* pixels = image.constScanLine(int(tile.y)) + tile.x * 4;
        if (tile.height > 1 && row_bytes != u32(image.bytesPerLine())) {
            for (u32 row = 0; row < tile.height; ++row)
                std::memcpy(packed_.get() + row * row_bytes,
                            image.constScanLine(int(tile.y + row)) + tile.x * 4, row_bytes);
            pixels = packed_.get();
        }
        QMutexLocker lock(&transaction_);
        return transport_.tile(id, tile, pixels, tile.source_length, deadline());
    }
    xos::i64 commit_frame(xos::u64 id, xos::u64 serial) {
        QMutexLocker lock(&transaction_);
        return transport_.commit(id, serial, deadline());
    }
#ifdef XOS_QPA_WINDOW_CONTROL
    xos::i64 input_state(xos::u64 id, xos::interactium::input_state_reply& state) {
        QMutexLocker lock(&transaction_);
#if defined(XOS_SESSION_APPEARANCE) && !defined(XOS_RESIDENT_SHELL)
        xos::interactium::input_appearance_reply reply{};
        const auto result = transport_.input_appearance(id, reply, deadline());
        if (result) return result;
        state = reply.input;
        const auto revision = reply.appearance.revision;
        if (appearance_revision_ != revision) {
            // The application owns the palette. A popup or window that happened
            // to poll first can disappear before this delivery runs.
            const int scheme = static_cast<int>(reply.appearance.value.scheme);
            auto *app = QCoreApplication::instance();
            if (app && QMetaObject::invokeMethod(app, [app, scheme, revision] {
                app->setProperty("xosAppearanceScheme", scheme);
                std::printf("[qpa-appearance] revision=%llu scheme=%d\n",
                            static_cast<unsigned long long>(revision), scheme);
            }, Qt::QueuedConnection)) appearance_revision_ = revision;
        }
        return 0;
#else
        return transport_.input_state(id, state, deadline());
#endif
    }
#else
    xos::i64 input(xos::u64 id, xos::interactium::input_payload& event) {
        QMutexLocker lock(&transaction_);
        return transport_.input(id, event, deadline());
    }
#endif
};

void cursor::changeCursor(QCursor *value, QWindow *) {
    if (!client_ || !value) return;
    using xos::interactium::cursor_shape;
    cursor_shape shape = cursor_shape::arrow;
    switch (value->shape()) {
    case Qt::PointingHandCursor: case Qt::OpenHandCursor: case Qt::ClosedHandCursor:
        shape = cursor_shape::hover; break;
    case Qt::WaitCursor: shape = cursor_shape::busy; break;
    case Qt::BusyCursor: shape = cursor_shape::background_running; break;
    case Qt::ForbiddenCursor: case Qt::WhatsThisCursor: shape = cursor_shape::unavailable; break;
    case Qt::SizeAllCursor: case Qt::DragMoveCursor: shape = cursor_shape::move; break;
    case Qt::SizeHorCursor: case Qt::SplitHCursor: shape = cursor_shape::left_right; break;
    case Qt::SizeVerCursor: case Qt::SplitVCursor: shape = cursor_shape::up_down; break;
    case Qt::SizeBDiagCursor: shape = cursor_shape::left_angled; break;
    case Qt::SizeFDiagCursor: shape = cursor_shape::right_angled; break;
    case Qt::DragCopyCursor: shape = cursor_shape::zoom_in; break;
    case Qt::DragLinkCursor: shape = cursor_shape::zoom_out; break;
    case Qt::UpArrowCursor: shape = cursor_shape::left; break;
    default: shape = cursor_shape::arrow; break;
    }
    (void)client_->set_cursor_shape(shape);
}

class window final : public QPlatformWindow {
    interactium_connection* client_ = nullptr;
    xos::u64 id_ = 0;
    xos::u64 frame_serial_ = 0;
    std::atomic<bool> stopping{false};
    // One input pump per Qt process, independent of popup/dialog count.
    static inline QMutex inputWindowsMutex;
    static inline QList<window *> inputWindows;
    static inline pthread_t inputThread{};
    static inline std::atomic<bool> inputStopping{false};
    xos::u64 nextDrop=0;
    std::unique_ptr<QObject> delivery;
    bool connected=false, visible=false;
    static void change_focus(QWindow *target) {
#ifdef XOS_QPA_PINYIN
        // Qt may commit composition before delivering FocusOut. Discard the
        // old window's preedit before handing focus to Qt or another process.
        if (auto *old = QGuiApplication::focusWindow(); old && old != target)
            QGuiApplication::inputMethod()->reset();
#endif
        WSI::handleFocusWindowChanged(target);
    }
#ifdef XOS_QPA_WINDOW_CONTROL
    // GUI visibility changes invalidate samples collected before a hide/show.
    std::atomic<unsigned> visibility_epoch{0};
    unsigned sampled_epoch = 0;
    bool last_focus = false;
    void sync_focus(unsigned epoch, bool focused) {
        if (sampled_epoch == epoch && last_focus == focused) return;
        sampled_epoch = epoch;
        last_focus = focused;
        QMetaObject::invokeMethod(delivery.get(), [this, epoch, focused] {
            if (!visible || visibility_epoch.load() != epoch || stopping.load()) return;
            auto* target = QPlatformWindow::window();
            if (focused) {
                if (QGuiApplication::focusWindow() != target) change_focus(target);
            } else {
                if (QGuiApplication::focusWindow() == target) change_focus(nullptr);
                if (target->type() == Qt::Popup) WSI::handleCloseEvent(target);
            }
            std::printf("[qpa-focus] object=%llu active=%u popup=%u\n",
                        (unsigned long long)id_, unsigned(focused), unsigned(target->type() == Qt::Popup));
        }, Qt::QueuedConnection);
    }
#endif
    bool pointer_inside=false;
    xos::u64 sequence=0;
    Key held[512];
    Qt::MouseButtons mouseButtons;
    QPointF position;
    void deliver(const xos::interactium::input_payload &e, ulong receivedTime) {
        Q_ASSERT(QThread::currentThread()==QPlatformWindow::window()->thread());
        if(stopping.load() || !visible) return;
        if(e.input_sequence<=sequence) qFatal("XOS QPA: input sequence regression");
        sequence=e.input_sequence;
        const auto time = receivedTime;
#ifdef XOS_QPA_TRACE
        std::printf("[qpa-input] seq=%llu kind=%u code=%u mods=%u buttons=%u lost=%u pos=%d,%d\n",
            (unsigned long long)e.input_sequence,unsigned(e.kind),e.code,e.modifiers,e.buttons,e.lost,e.x,e.y);
#endif
        const auto mods=modifiers(e.modifiers);
#ifdef XOS_QPA_PINYIN
        if (e.lost || e.kind == xos::interactium::input_kind::resync)
            QGuiApplication::inputMethod()->reset();
#endif
#ifdef XOS_QPA_WINDOW_CONTROL
        if (e.kind == xos::interactium::input_kind::close) {
            WSI::handleCloseEvent(QPlatformWindow::window());
            return;
        }
#endif
        if(e.kind==xos::interactium::input_kind::key_press ||
           e.kind==xos::interactium::input_kind::key_release) {
            Key key=mapKey(e.code,e.modifiers);
            if(e.code<512) {
                if(e.kind==xos::interactium::input_kind::key_press) held[e.code]=key;
                else { if(held[e.code].key) key=held[e.code]; held[e.code]={}; }
            }
#ifdef XOS_QPA_TEXT_CLIPBOARD
            if (e.kind == xos::interactium::input_kind::key_press && mods == Qt::ControlModifier &&
                (key.key == Qt::Key_C || key.key == Qt::Key_V)) {
                client_->clipboard.shortcut(QPlatformWindow::window(), id_, e.input_sequence, time, key.key);
                return;
            }
#endif
            if(key.key) WSI::handleKeyEvent(QPlatformWindow::window(),time,
                e.kind==xos::interactium::input_kind::key_press?QEvent::KeyPress:QEvent::KeyRelease,
                key.key,mods,key.text);
        } else if(e.kind==xos::interactium::input_kind::pointer ||
                  e.kind==xos::interactium::input_kind::pointer_motion ||
                  e.kind==xos::interactium::input_kind::resync) {
            if(e.kind==xos::interactium::input_kind::resync) {
                for(auto &key:held) {
                    if(key.key) WSI::handleKeyEvent(QPlatformWindow::window(),QEvent::KeyRelease,key.key,Qt::NoModifier);
                    key={};
                }
            }
            position={qreal(e.x-geometry().x()),qreal(e.y-geometry().y())};
            pointerPosition = QPoint(e.x, e.y);
            const QPointF globalPosition(pointerPosition);
            const bool inside = geometry().contains(pointerPosition);
            if (inside != pointer_inside) {
                pointer_inside = inside;
                if (inside) WSI::handleEnterEvent(QPlatformWindow::window(), position, globalPosition);
                else WSI::handleLeaveEvent(QPlatformWindow::window());
            }
            const auto next=buttons(e.buttons);
            for(Qt::MouseButton b : {Qt::LeftButton,Qt::RightButton,Qt::MiddleButton}) {
                if(bool(mouseButtons&b)!=bool(next&b)) {
                    if(next&b) mouseButtons|=b; else mouseButtons&=~b;
                    WSI::handleMouseEvent(QPlatformWindow::window(),time,position,globalPosition,mouseButtons,b,
                        (next&b)?QEvent::MouseButtonPress:QEvent::MouseButtonRelease,mods);
                    if (b==Qt::RightButton && !(next&b))
                        WSI::handleContextMenuEvent(QPlatformWindow::window(),true,
                            position.toPoint(),globalPosition.toPoint(),mods);
                }
            }
            WSI::handleMouseEvent(QPlatformWindow::window(),time,position,globalPosition,mouseButtons,Qt::NoButton,QEvent::MouseMove,mods);
        }
    }
    QMutex inputQueueMutex;
    QList<QPair<xos::interactium::input_payload,ulong>> inputQueue;
    bool inputDeliveryQueued=false;
    void drainInputQueue() {
        QList<QPair<xos::interactium::input_payload,ulong>> batch;
        {
            QMutexLocker lock(&inputQueueMutex);
            batch.swap(inputQueue);
            inputDeliveryQueued=false;
        }
        for(const auto &item:batch)deliver(item.first,item.second);
    }
    void queueInput(const xos::interactium::input_payload &event,ulong receivedTime) {
        bool schedule=false;
        {
            QMutexLocker lock(&inputQueueMutex);
            if(event.kind==xos::interactium::input_kind::pointer_motion&&!inputQueue.isEmpty()&&
               inputQueue.back().first.kind==xos::interactium::input_kind::pointer_motion&&
               inputQueue.back().first.buttons==event.buttons)inputQueue.back()={event,receivedTime};
            else inputQueue.append({event,receivedTime});
            if(!inputDeliveryQueued){inputDeliveryQueued=true;schedule=true;}
        }
        if(schedule)QMetaObject::invokeMethod(delivery.get(),[this]{drainInputQueue();},Qt::QueuedConnection);
    }
    void pollInput() {
        if(xos::thread::clock()>=nextDrop) {
            nextDrop=xos::thread::clock()+20000000;
            xos::interactium::file_drop_payload drop{};
            if(client_->fileDrop(id_,drop))QMetaObject::invokeMethod(delivery.get(),[this,drop]{
                auto *app=QCoreApplication::instance();
                app->setProperty("xosFileDropOffer",QByteArray(reinterpret_cast<const char*>(drop.offer),drop.length));
                app->setProperty("xosFileDropPosition",QPoint(drop.x,drop.y));
                app->setProperty("xosFileDropCopy",bool(drop.modifiers&2));
                app->setProperty("xosFileDropAccepted",false);
                QEvent event(static_cast<QEvent::Type>(QEvent::User+176));QCoreApplication::sendEvent(app,&event);
                struct { xos::u64 serial; xos::i64 result; } completion{drop.serial,app->property("xosFileDropAccepted").toBool()?0:-1};
                client_->fileCall(xos::interactium::message_type::file_drop_complete,id_,&completion,sizeof(completion));
                app->setProperty("xosFileDropOffer",QVariant());
                std::printf("[qpa-drop] serial=%llu accepted=%d\n",(unsigned long long)drop.serial,int(completion.result==0));
            },Qt::QueuedConnection);
        }
#ifdef XOS_QPA_WINDOW_CONTROL
        const auto epoch = visibility_epoch.load();
        xos::interactium::input_state_reply state{};
        const auto result = client_->input_state(id_, state);
        if (!result) {
            sync_focus(epoch, state.flags & xos::interactium::input_focused);
            if (state.flags & xos::interactium::input_present)
                queueInput(state.event, ulong(xos::thread::clock()/1000000));
            return;
        }
#else
        xos::interactium::input_payload event{};
        const xos::i64 result=client_->input(id_,event);
        if(result==0) {
            queueInput(event,ulong(xos::thread::clock()/1000000));
        }
#endif
        if(result && result!=xos::process_error_would_block) {
            QMetaObject::invokeMethod(delivery.get(),[]{
                qWarning("XOS QPA: Interactium disconnected"); QCoreApplication::exit(72);
            },Qt::QueuedConnection);
        }
    }
    static void inputLoop() {
        while(!inputStopping.load(std::memory_order_acquire)) {
            const auto deadline=pauseUntil.load();
            if(deadline>xos::thread::clock()) xos::thread::sleep_until(deadline);
            {
                // Unregistering a window waits for its last IPC poll. Posted
                // deliveries use its QObject context and die with that context.
                QMutexLocker lock(&inputWindowsMutex);
                for(auto *surface:inputWindows)surface->pollInput();
            }
            xos::thread::sleep_until(xos::thread::clock()+5000000);
        }
        std::printf("[qpa] input-thread-exit\n");
    }

public:
#ifdef XOS_RESIDENT_SHELL
    interactium_connection& connection() { return *client_; }
#ifdef XOS_SESSION_APPEARANCE
    xos::i64 publish_appearance(bool daybreak) { return client_->publish_appearance(id_, daybreak); }
#endif
#endif
    xos::i64 fileCall(xos::interactium::message_type type,const void* bytes=nullptr,xos::u32 length=0) {
        return client_->fileCall(type,id_,bytes,length);
    }
    window(QWindow *w, interactium_connection& client) : QPlatformWindow(w),client_(&client) {
        QRect requested=w->geometry();
        if(requested.width()<=0 || requested.height()<=0) requested=QRect(80,80,640,420);
        if(requested.width()>800 || requested.height()>600)
            qFatal("XOS QPA: requested Interactium window exceeds 800x600");
        if(requested.x()==0 && requested.y()==0)
            requested.moveTo((int(client.width())-requested.width())/2,
                             (int(client.height())-requested.height())/2);
        const auto rc=client_->create_window(requested,id_,w->property("xosDesktopSurface").toBool());
        if(rc) qFatal("XOS QPA: Interactium create-window failed (%lld)",(long long)rc);
        connected=true;
        QPlatformWindow::setGeometry(requested);
        WSI::handleGeometryChange(w,requested);
        delivery=std::make_unique<QObject>();
        {
            QMutexLocker lock(&inputWindowsMutex);
            const bool first=inputWindows.isEmpty();
            inputWindows.append(this);
            if(first) {
                inputStopping.store(false,std::memory_order_release);
                const int result=pthread_create(&inputThread,nullptr,[](void *)->void* {
                    inputLoop();return nullptr;
                },nullptr);
                if(result)qFatal("XOS QPA: input thread resource allocation failed (%d)",result);
                std::printf("[qpa] shared-input-thread-start\n");
            }
        }
        std::printf("[qpa] surface-created\n");
    }
    ~window() override {
        stopping.store(true,std::memory_order_release);
        bool last=false;
        {
            QMutexLocker lock(&inputWindowsMutex);
            inputWindows.removeAll(this);
            last=inputWindows.isEmpty();
            if(last)inputStopping.store(true,std::memory_order_release);
        }
        if(last && pthread_join(inputThread,nullptr))qFatal("XOS QPA: input thread join failed");
        if(connected) (void)client_->destroy_window(id_);
        connected=false;
        delivery.reset();
        std::printf(last ? "[qpa] interactium-window-destroyed input-thread-joined\n"
                         : "[qpa] interactium-window-destroyed\n");
    }
    void setGeometry(const QRect& requested) override {
        if(requested.width()<=0 || requested.height()<=0 || requested.width()>800 || requested.height()>600)
            return;
        QPlatformWindow::setGeometry(requested);
        // Qt can resize before the first show. Sending a hidden configure
        // here would relinquish the activation granted when the window was
        // created. setVisible sends the latest geometry on every show.
        if(connected && visible && client_->configure(id_,requested,true)!=0)
            qWarning("XOS QPA: Interactium configure failed");
        WSI::handleGeometryChange(QPlatformWindow::window(),requested);
    }
    void setVisible(bool v) override {
        if (!v && pointer_inside) {
            WSI::handleLeaveEvent(QPlatformWindow::window());
            pointer_inside = false;
        }
        visible=v;
        if(connected && client_->configure(id_,geometry(),v)!=0)
            qWarning("XOS QPA: Interactium visibility update failed");
        const bool activated = v && client_->focus(id_) == 0;
        if(v && !activated) qWarning("XOS QPA: Interactium focus failed");
#ifdef XOS_QPA_WINDOW_CONTROL
        visibility_epoch.fetch_add(1);
#endif
        if(activated || (!v && QGuiApplication::focusWindow()==QPlatformWindow::window()))
            change_focus(activated?QPlatformWindow::window():nullptr);
        WSI::handleExposeEvent(QPlatformWindow::window(),v?QRegion(QRect(QPoint(),geometry().size())):QRegion());
    }
    bool isExposed() const override { return visible; }
    void requestActivateWindow() override {
        if(visible && !client_->focus(id_)) change_focus(QPlatformWindow::window());
    }
    xos::i64 flush(const QImage& image,const QRegion& region) {
        using namespace xos;
        using namespace xos::interactium;
        if(!connected) return process_error_state;
        const auto serial=++frame_serial_;
        const frame_payload frame{serial,u32(image.width()),u32(image.height()),
                                  u32(image.bytesPerLine()),pixel_format::argb8888_premultiplied,
                                  u64(image.sizeInBytes())};
        auto rc=client_->begin_frame(id_,frame);
        if(rc) return rc;
        for (const QRect& rect : region) {
            // A complete 800-pixel row fits both transports. Preserve the
            // original stride/offset while sending tightly packed damage.
            const u32 width = u32(rect.width());
            if (!width) continue;
            const int rows = int(client_->tile_capacity() / (width * 4));
            if (!rows) return process_error_invalid;
            for (int y = rect.y(); y <= rect.bottom(); y += rows) {
                const u32 height = u32(qMin(rows, rect.bottom() - y + 1));
                const tile_payload tile{serial, u32(rect.x()), u32(y), width, height,
                    u32(y * image.bytesPerLine() + rect.x() * 4), width * height * 4, 0};
                rc = client_->write_tile(id_, tile, image);
                if (rc) return rc;
            }
        }
        return client_->commit_frame(id_,serial);
    }
};
class backing_store final : public QPlatformBackingStore {
    QImage image;
public:
    explicit backing_store(QWindow *w):QPlatformBackingStore(w){}
    QPaintDevice *paintDevice() override { return &image; }
    void resize(const QSize &s,const QRegion &) override {
        if(s.isEmpty() || s.width()>800 || s.height()>600)
            qFatal("XOS QPA: backing store exceeds Interactium surface limits");
        if(image.size()==s) return;
        image=QImage(s,QImage::Format_ARGB32_Premultiplied);
        if(image.isNull()) qFatal("XOS QPA: backing store allocation failed");
        image.fill(Qt::transparent);
    }
    void flush(QWindow *w,const QRegion &region,const QPoint &offset) override {
#ifdef XOS_QPA_TRACE
        std::printf("[qpa-flush] same=%d offset=%d,%d rects=%d\n",
            w==window(),offset.x(),offset.y(),region.rectCount());
#endif
        if(!offset.isNull() || w!=window()) qFatal("XOS QPA: child/offset flush unsupported");
        auto *platform=static_cast<::window*>(w->handle());
        const QRegion clipped=region.intersected(image.rect());
#ifndef XOS_QPA_QUIET_FRAMES
        const auto begin=xos::thread::clock();
#endif
        const auto rc=platform->flush(image,clipped);
        if(rc) { qWarning("XOS QPA: Interactium frame commit failed (%lld)",(long long)rc); QCoreApplication::exit(72); return; }
#ifndef XOS_QPA_QUIET_FRAMES
        std::printf("[qpa-frame] rects=%d stride=%d ns=%llu\n",clipped.rectCount(),image.bytesPerLine(),
            (unsigned long long)(xos::thread::clock()-begin));
#endif
    }
};
class integration final : public QPlatformIntegration {
    screen *screen_;
    mutable ::fonts fonts;
    interactium_connection client_;
#ifdef XOS_QPA_PINYIN
    mutable mobius::input::pinyin_context pinyin_;
#endif
public:
    integration() {
        const auto rc=client_.open();
        if (rc) {
            // The platform plugin is still being constructed. There is no Qt
            // event loop to exit, and no screen or input thread to tear down.
            std::fprintf(stderr, "XOS QPA: Interactium connect/hello failed (%lld)\n", (long long)rc);
            std::fflush(stderr);
            std::_Exit(72);
        }
        screen_=new screen(client_.width(),client_.height(),&client_);
        WSI::handleScreenAdded(screen_);
        std::printf("[qpa] initialized Qt=6.8.3 backend=Interactium width=%u height=%u\n",client_.width(),client_.height());
    }
    ~integration() override { WSI::handleScreenRemoved(screen_); }
    bool hasCapability(Capability c) const override {
        if(c==OpenGL || c==RhiBasedRendering || c==ThreadedPixmaps) return false;
        return QPlatformIntegration::hasCapability(c);
    }
    QPlatformWindow *createPlatformWindow(QWindow *w) const override {
        auto *app=QCoreApplication::instance();
        if(app->property("xosDesktopNextWindow").toBool()) {
            app->setProperty("xosDesktopNextWindow",false);
            w->setProperty("xosDesktopSurface",true);
        }
        return new window(w,const_cast<interactium_connection&>(client_));
    }
    QPlatformBackingStore *createPlatformBackingStore(QWindow *w) const override { return new backing_store(w); }
    QAbstractEventDispatcher *createEventDispatcher() const override { return new gui_dispatcher; }
    QPlatformFontDatabase *fontDatabase() const override { return &fonts; }
#ifdef XOS_QPA_PINYIN
    QPlatformInputContext *inputContext() const override { return &pinyin_; }
#endif
#ifdef XOS_QPA_TEXT_CLIPBOARD
    QPlatformClipboard *clipboard() const override {
        return &const_cast<interactium_connection&>(client_).clipboard;
    }
#endif
};
}
#ifdef XOS_RESIDENT_SHELL
namespace mobius {
#ifdef XOS_SESSION_APPEARANCE
xos::i64 publish_appearance(QWindow *desktop, bool daybreak) {
    if (!desktop || !desktop->handle()) return xos::process_error_state;
    return static_cast<window*>(desktop->handle())->publish_appearance(daybreak);
}
#endif
xos::i64 application_windows(QWindow *desktop, xos::u64 pid, xos::u64 generation,
                             xos::interactium::application_windows_reply& result) {
    if (!desktop || !desktop->handle()) return xos::process_error_state;
    auto& connection = static_cast<window*>(desktop->handle())->connection();
    return connection.application_windows(pid, generation, result);
}
xos::i64 manage_window(QWindow *desktop, xos::u64 object, xos::u64 pid, xos::u64 generation,
                       xos::interactium::window_action action) {
    if (!desktop || !desktop->handle()) return xos::process_error_state;
    auto& connection = static_cast<window*>(desktop->handle())->connection();
    return connection.manage_window(object, pid, generation, action);
}
}
#endif
extern "C" long long xos_file_drag_begin(QWindow *w,const char *bytes,unsigned length) {
    if(!w||!w->handle())return -1;
    return static_cast<window*>(w->handle())->fileCall(xos::interactium::message_type::file_drag_begin,bytes,length);
}
extern "C" long long xos_file_drag_status(QWindow *w) {
    if(!w||!w->handle())return -1;
    return static_cast<window*>(w->handle())->fileCall(xos::interactium::message_type::file_drag_status);
}
extern "C" void xos_file_drag_cancel(QWindow *w) {
    if(w&&w->handle())static_cast<window*>(w->handle())->fileCall(xos::interactium::message_type::file_drag_cancel);
}

extern "C" void xos_qpa_pause_input(unsigned milliseconds) {
    pauseUntil.store(xos::thread::clock()+xos::u64(milliseconds)*1000000);
}
class QXosIntegrationPlugin final : public QPlatformIntegrationPlugin {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID QPlatformIntegrationFactoryInterface_iid FILE "xos.json")
public:
    QPlatformIntegration *create(const QString &key,const QStringList &) override {
        return key==QStringLiteral("xos")?new integration:nullptr;
    }
};
#include "qxos.moc"
