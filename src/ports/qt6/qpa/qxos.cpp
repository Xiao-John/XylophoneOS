// SPDX-License-Identifier: Apache-2.0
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
#include <private/qfreetypefontdatabase_p.h>
#include "qeventdispatcher_xos_p.h"
#include <xos/interactium_abi.hpp>
#include <xos/process_abi.hpp>
#include <xos/sdk.hpp>
#include <xos/thread_core.hpp>
#include <atomic>
#include <memory>
#include <cstdio>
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
xos::u8 packed_frame[xos::ipc_buffer_max_bytes];

class interactium_connection {
    xos::ipc_channel channel_{};
    QMutex transaction_;
    xos::u64 session_ = 0;
    xos::u64 sequence_ = 0;
    xos::u32 width_ = 0, height_ = 0;

    template <unsigned N>
    xos::i64 exchange(xos::interactium::message_type type, xos::u64 object,
                      const void* payload, xos::u32 payload_length,
                      const xos::u8* data, xos::u32 data_length,
                      xos::interactium::wire_header& reply, xos::u8 (&reply_payload)[N],
                      xos::u32& reply_length, bool hello = false,
                      const void* bulk_buffer = nullptr, xos::u64 bulk_length = 0) {
        using namespace xos;
        using namespace xos::interactium;
        const u64 total = sizeof(wire_header) + u64(payload_length) + data_length;
        if (total > process_pipe_bytes || (payload_length && !payload) || (data_length && !data) ||
            (bulk_length && (!bulk_buffer || bulk_length > ipc_buffer_max_bytes)))
            return process_error_invalid;
        QMutexLocker lock(&transaction_);
        alignas(8) u8 request[process_pipe_bytes]{};
        wire_header header{protocol_version, static_cast<u32>(total), type, 0, ++sequence_,
                           hello ? 0 : session_, object, payload_length + data_length, 0};
        auto* out = request;
        const auto* header_bytes = reinterpret_cast<const u8*>(&header);
        for (u32 i = 0; i < sizeof(header); ++i) out[i] = header_bytes[i];
        const auto* payload_bytes = static_cast<const u8*>(payload);
        for (u32 i = 0; i < payload_length; ++i) out[sizeof(header) + i] = payload_bytes[i];
        for (u32 i = 0; i < data_length; ++i)
            out[sizeof(header) + payload_length + i] = data[i];
        if (sdk::ipc_wait(channel_.send, ipc_wait_mode::send) != 0 ||
            (bulk_length ? sdk::ipc_send_buffer(channel_.send, request, total, bulk_buffer, bulk_length)
                         : sdk::ipc_send(channel_.send, request, total)) != 0 ||
            sdk::ipc_wait(channel_.receive, ipc_wait_mode::receive) != 0) return process_error_state;
        alignas(8) u8 response[process_pipe_bytes]{};
        const i64 received = sdk::ipc_recv(channel_.receive, response, sizeof(response));
        if (received < static_cast<i64>(sizeof(wire_header))) return process_error_state;
        for (u32 i = 0; i < sizeof(reply); ++i)
            reinterpret_cast<u8*>(&reply)[i] = response[i];
        if (reply.version != protocol_version || reply.size != static_cast<u32>(received) ||
            reply.sequence != header.sequence || reply.payload_length !=
                static_cast<u32>(received) - sizeof(wire_header) || reply.session !=
                (hello ? reply.session : session_) || reply.payload_length > N) return process_error_invalid;
        reply_length = reply.payload_length;
        for (u32 i = 0; i < reply_length; ++i) reply_payload[i] = response[sizeof(wire_header) + i];
        return 0;
    }

    xos::i64 status_call(xos::interactium::message_type type, xos::u64 object,
                         const void* payload, xos::u32 length,
                         const void* bulk_buffer = nullptr, xos::u64 bulk_length = 0) {
        using namespace xos;
        using namespace xos::interactium;
        wire_header reply{};
        u8 body[sizeof(input_payload)]{};
        u32 body_length = 0;
        const i64 rc = exchange(type, object, payload, length, nullptr, 0,
                                reply, body, body_length, false, bulk_buffer, bulk_length);
        if (rc != 0) return rc;
        if (reply.type != message_type::ack || body_length != sizeof(status_payload))
            return process_error_invalid;
        status_payload status{};
        for (u32 i = 0; i < sizeof(status); ++i) reinterpret_cast<u8*>(&status)[i] = body[i];
        return status.result;
    }

public:
    ~interactium_connection() {
        if (session_ != 0) (void)status_call(xos::interactium::message_type::disconnect, 0, nullptr, 0);
        if (channel_.send) (void)xos::sdk::ipc_channel_close(channel_.send);
    }
    xos::i64 open() {
        using namespace xos;
        using namespace xos::interactium;
        const i64 connected = sdk::ipc_name_connect("interactium", channel_);
        if (connected != 0) return connected;
        const hello_payload hello{protocol_version, 0, 800, 600};
        wire_header reply{};
        u8 body[sizeof(hello_reply_payload)]{};
        u32 body_length = 0;
        const i64 rc = exchange(message_type::hello, 0, &hello, sizeof(hello), nullptr, 0,
                                reply, body, body_length, true);
        if (rc != 0 || reply.type != message_type::hello_reply ||
            body_length != sizeof(hello_reply_payload)) return process_error_state;
        hello_reply_payload hello_reply{};
        for (u32 i = 0; i < sizeof(hello_reply); ++i)
            reinterpret_cast<u8*>(&hello_reply)[i] = body[i];
        if (hello_reply.server_version != protocol_version || hello_reply.session_epoch == 0 ||
            hello_reply.screen_width == 0 || hello_reply.screen_height == 0 ||
            hello_reply.screen_width > 800 || hello_reply.screen_height > 600)
            return process_error_invalid;
        session_ = reply.session;
        width_ = hello_reply.screen_width;
        height_ = hello_reply.screen_height;
        return 0;
    }
    xos::i64 fileCall(xos::interactium::message_type type,xos::u64 id,const void* bytes=nullptr,xos::u32 length=0) {
        return status_call(type,id,bytes,length);
    }
    bool fileDrop(xos::u64 id,xos::interactium::file_drop_payload &drop) {
        using namespace xos;using namespace xos::interactium;
        wire_header reply{};u8 body[sizeof(file_drop_payload)]{};u32 length=0;
        if(exchange(message_type::file_drop_poll,id,nullptr,0,nullptr,0,reply,body,length)!=0||
           reply.type!=message_type::file_drop_poll||length!=sizeof(drop))return false;
        for(u32 i=0;i<length;++i)reinterpret_cast<u8*>(&drop)[i]=body[i];
        return drop.length>0&&drop.length<=max_file_offer;
    }
    xos::u32 width() const { return width_; }
    xos::u32 height() const { return height_; }
    xos::i64 create_window(const QRect& geometry, xos::u64& id, bool desktop) {
        using namespace xos;
        using namespace xos::interactium;
        const create_window_payload create{geometry.x(), geometry.y(), u32(geometry.width()),
                                           u32(geometry.height()), desktop?window_role::desktop:window_role::normal, 0, 0};
        wire_header reply{}; u8 body[sizeof(status_payload)]{}; u32 length = 0;
        const i64 rc = exchange(message_type::create_window, 0, &create, sizeof(create), nullptr, 0,
                                reply, body, length);
        if (rc != 0 || reply.type != message_type::ack || length != sizeof(status_payload))
            return process_error_state;
        status_payload status{};
        for (u32 i = 0; i < sizeof(status); ++i) reinterpret_cast<u8*>(&status)[i] = body[i];
        id = reply.object;
        return id != 0 ? status.result : process_error_invalid;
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
    xos::i64 write_tile(xos::u64 id, const xos::interactium::tile_payload& tile,
                        const xos::u8* pixels, xos::u32 length) {
        using namespace xos;
        using namespace xos::interactium;
        wire_header reply{}; u8 body[sizeof(status_payload)]{}; u32 reply_length = 0;
        const i64 rc = exchange(message_type::write_tile, id, &tile, sizeof(tile), pixels, length,
                                reply, body, reply_length);
        if (rc != 0 || reply.type != message_type::ack || reply_length != sizeof(status_payload))
            return process_error_state;
        status_payload status{};
        for (u32 i = 0; i < sizeof(status); ++i) reinterpret_cast<u8*>(&status)[i] = body[i];
        return status.result;
    }
    xos::i64 commit_frame(xos::u64 id, xos::u64 serial) {
        const xos::interactium::commit_payload commit{serial, 0, 0};
        return status_call(xos::interactium::message_type::commit_frame, id, &commit, sizeof(commit));
    }
    xos::i64 frame_batch(xos::u64 id, const xos::interactium::frame_batch_payload& batch,
                         const void* pixels, xos::u64 length) {
        return status_call(xos::interactium::message_type::frame_batch, id, &batch, sizeof(batch), pixels, length);
    }
    xos::i64 input(xos::u64 id, xos::interactium::input_payload& event) {
        using namespace xos;
        using namespace xos::interactium;
        wire_header reply{}; u8 body[sizeof(input_payload)]{}; u32 length = 0;
        const i64 rc = exchange(message_type::input, id, nullptr, 0, nullptr, 0,
                                reply, body, length);
        if (rc != 0) return rc;
        if (reply.type == message_type::ack && length == sizeof(status_payload)) {
            status_payload status{};
            for (u32 i = 0; i < sizeof(status); ++i) reinterpret_cast<u8*>(&status)[i] = body[i];
            return status.result;
        }
        if (reply.type != message_type::input || length != sizeof(event)) return process_error_invalid;
        for (u32 i = 0; i < sizeof(event); ++i) reinterpret_cast<u8*>(&event)[i] = body[i];
        return 0;
    }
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
        if(e.kind==xos::interactium::input_kind::key_press ||
           e.kind==xos::interactium::input_kind::key_release) {
            Key key=mapKey(e.code,e.modifiers);
            if(e.code<512) {
                if(e.kind==xos::interactium::input_kind::key_press) held[e.code]=key;
                else { if(held[e.code].key) key=held[e.code]; held[e.code]={}; }
            }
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
        xos::interactium::input_payload event{};
        const xos::i64 result=client_->input(id_,event);
        if(result==0) {
            queueInput(event,ulong(xos::thread::clock()/1000000));
        } else if(result!=xos::process_error_would_block) {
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
        std::printf("[qpa] interactium-window-destroyed\n");
    }
    void setGeometry(const QRect& requested) override {
        if(requested.width()<=0 || requested.height()<=0 || requested.width()>800 || requested.height()>600)
            return;
        QPlatformWindow::setGeometry(requested);
        if(connected && client_->configure(id_,requested,visible)!=0)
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
        if(v && client_->focus(id_)!=0) qWarning("XOS QPA: Interactium focus failed");
        WSI::handleFocusWindowChanged(v?QPlatformWindow::window():nullptr);
        WSI::handleExposeEvent(QPlatformWindow::window(),v?QRegion(geometry()):QRegion());
    }
    bool isExposed() const override { return visible; }
    void requestActivateWindow() override {
        if(visible) { (void)client_->focus(id_); WSI::handleFocusWindowChanged(QPlatformWindow::window()); }
    }
    xos::i64 flush(const QImage& image,const QRegion& region) {
        using namespace xos;
        using namespace xos::interactium;
        if(!connected) return process_error_state;
        if(region.isEmpty()) return 0;
        const auto serial=++frame_serial_;
        QRegion clipped=region.intersected(image.rect());
        if(clipped.rectCount()>int(max_dirty_rects)) clipped=QRegion(image.rect());
        frame_batch_payload batch{};
        batch.frame={serial,u32(image.width()),u32(image.height()),
                     u32(image.bytesPerLine()),pixel_format::argb8888_premultiplied,
                     u64(image.sizeInBytes())};
        u64 packed_size=0;
        for(const QRect& rect:clipped) {
            if(rect.isEmpty()) continue;
            const auto index=batch.dirty_rect_count++;
            batch.dirty_rects[index]={u32(rect.x()),u32(rect.y()),u32(rect.width()),u32(rect.height())};
            const u64 bytes=u64(rect.width())*rect.height()*4;
            if(bytes>sizeof(packed_frame)-packed_size) return process_error_invalid;
            for(int row=0;row<rect.height();++row)
                std::memcpy(packed_frame+packed_size+u64(row)*rect.width()*4,
                            image.constScanLine(rect.y()+row)+rect.x()*4,rect.width()*4);
            packed_size+=bytes;
        }
        if(!batch.dirty_rect_count) return 0;
        return client_->frame_batch(id_,batch,packed_frame,packed_size);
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
#ifdef XOS_QPA_TRACE
        const auto begin=xos::thread::clock();
#endif
        const auto rc=platform->flush(image,clipped);
        if(rc) { qWarning("XOS QPA: Interactium frame commit failed (%lld)",(long long)rc); QCoreApplication::exit(72); return; }
#ifdef XOS_QPA_TRACE
        std::printf("[qpa-frame] rects=%d stride=%d ns=%llu\n",clipped.rectCount(),image.bytesPerLine(),
            (unsigned long long)(xos::thread::clock()-begin));
#endif
    }
};
class integration final : public QPlatformIntegration {
    screen *screen_;
    mutable ::fonts fonts;
    interactium_connection client_;
public:
    integration() {
        const auto rc=client_.open();
        if(rc) qFatal("XOS QPA: Interactium connect/hello failed (%lld)",(long long)rc);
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
};
}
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
