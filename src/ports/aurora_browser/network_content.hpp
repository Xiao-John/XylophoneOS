// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include "content.hpp"
#include "network_policy.hpp"
#include "../browser_http/transport.hpp"
#include <QtCore/QCryptographicHash>
#include <cstdio>

namespace browser {
inline bool secure_location(const QString& location) {
    return location.startsWith(QStringLiteral("https://"), Qt::CaseInsensitive);
}
inline bool remote(const QString& location) {
    return location.startsWith(QStringLiteral("http://"), Qt::CaseInsensitive) || secure_location(location);
}
inline QString display_location(const QString& location) {
    return remote(location) ? location : QStringLiteral("file:") + location;
}
inline QString resolve_location(const QString& value, const QString& base, bool resource = false) {
    if (resource && !remote(base) && remote(value)) return {};
    if (value.startsWith(QStringLiteral("file:")))
        return resource && remote(base) ? QString{} : resolve(value, QStringLiteral("/web/start.html"));
    if (!remote(value) && !remote(base)) return resolve(value, base);
    const auto bytes = value.toUtf8();
    browser_http::url base_url{}, resolved{};
    const browser_http::url* relative_to = nullptr;
    if (remote(base)) {
        const auto encoded = base.toUtf8();
        if (browser_http::parse_url(encoded.constData(), static_cast<size_t>(encoded.size()), base_url) != browser_http::error::ok) return {};
        relative_to = &base_url;
    }
    if (remote_location(bytes.constData(), static_cast<size_t>(bytes.size()), relative_to, resource, resolved) != browser_http::error::ok) return {};
    char formatted[browser_http::max_url + 1]{};
    return format_location(resolved, formatted, sizeof(formatted)) ? QString::fromLatin1(formatted) : QString{};
}
inline bool resource_extension(const QString& location, const char* suffix) {
    return location.section('?', 0, 0).endsWith(QString::fromLatin1(suffix));
}
inline QString resolve_resource(const QString& value, const QString& base, const QString& document) {
    if (!remote(document)) {
        return remote(base) ? QString{} : resolve_location(value, base, true);
    }
    if (!remote(base)) return {};
    const auto document_bytes = document.toUtf8(), base_bytes = base.toUtf8(), reference = value.toUtf8();
    browser_http::url page{}, relative_to{}, result{};
    if (browser_http::parse_url(document_bytes.constData(), static_cast<size_t>(document_bytes.size()), page) != browser_http::error::ok ||
        browser_http::parse_url(base_bytes.constData(), static_cast<size_t>(base_bytes.size()), relative_to) != browser_http::error::ok ||
        remote_resource_location(reference.constData(), static_cast<size_t>(reference.size()), page, relative_to, result) != browser_http::error::ok) return {};
    char formatted[browser_http::max_url + 1]{};
    return format_location(result, formatted, sizeof(formatted)) ? QString::fromLatin1(formatted) : QString{};
}

#ifdef XOS_CLARKE_HTTPS
xos::i64 fetch_https(xos::u64 service, const browser_http::url& target,
                    unsigned char* bytes, size_t capacity, xos::u64 deadline,
                    browser_http::response& response);
#endif

class content_source {
    xos::u64 service_pid_;
    xos::net2::client network_;
    navigation_budget budget_{};
    bool connected_ = false, finished_ = false;
public:
    explicit content_source(xos::u64 service_pid = 0) : service_pid_(service_pid) {}
    ~content_source() { finish(); }
    content_source(const content_source&) = delete;
    content_source& operator=(const content_source&) = delete;
    void begin() { finish(); finished_ = false; budget_ = {}; }
    void finish() { network_.close(); connected_ = false; finished_ = true; }
    bool load(QString& location, QByteArray& bytes, int limit, QString& error,
              load_kind kind = load_kind::resource) {
        if (!remote(location)) return read(location, bytes, limit, error);
        bytes.clear();
        if (!service_pid_) { error = QStringLiteral("Start with --network from a configured shell"); return false; }
        if (finished_) { error = QStringLiteral("Resource was not loaded during navigation"); return false; }
        const auto encoded = location.toUtf8();
        browser_http::url target{};
        if (remote_location(encoded.constData(), static_cast<size_t>(encoded.size()), nullptr, false, target) != browser_http::error::ok) {
            error = QStringLiteral("Only numeric IPv4 HTTP addresses are available"); return false;
        }
        QByteArray response_bytes;
        browser_http::response response{};
        const bool secure = target.protocol == browser_http::scheme::https;
        const auto protocol = secure ? QStringLiteral("HTTPS") : QStringLiteral("HTTP");
        auto fetch_one = [&](const browser_http::url& requested, size_t capacity, xos::u64 deadline,
                              browser_http::response& reply, browser_http::url& supplied) {
            response_bytes.resize(static_cast<qsizetype>(capacity));
            auto* data = reinterpret_cast<xos::u8*>(response_bytes.data());
            xos::i64 result = 0;
            if (secure) {
#ifdef XOS_CLARKE_HTTPS
                result = fetch_https(service_pid_, requested, data, capacity, deadline, reply);
                supplied = requested;
#else
                error = QStringLiteral("HTTPS requires a configured trust profile");
                return false;
#endif
            } else {
                if (!connected_) {
                    result = network_.connect(service_pid_);
                    if (result) { error = QStringLiteral("Network service unavailable (%1)").arg(static_cast<qlonglong>(result)); return false; }
                    connected_ = true;
                }
                result = browser_http::fetch(network_, requested, data, capacity, deadline, reply, supplied, 0);
            }
            if (result) { error = QStringLiteral("%1 request failed (%2)").arg(protocol).arg(static_cast<qlonglong>(result)); return false; }
            return true;
        };
        auto now = [] { return xos::sdk::syscall(xos::sys_clock_monotonic); };
        switch (load_remote(budget_, kind, limit, target, response, now, fetch_one)) {
        case load_result::ok: break;
        case load_result::transport_error: return false; // The transport supplied its diagnostic.
        case load_result::request_budget: error = QStringLiteral("Navigation time or request budget exceeded"); return false;
        case load_result::byte_budget: error = QStringLiteral("Navigation byte budget exceeded"); return false;
        case load_result::oversized_response: error = QStringLiteral("HTTP response exceeds resource budget"); return false;
        case load_result::rejected_origin: error = QStringLiteral("HTTP response origin rejected"); return false;
        case load_result::rejected_redirect: error = QStringLiteral("HTTP redirect rejected"); return false;
        case load_result::http_status: error = QStringLiteral("HTTP status %1").arg(response.status); return false;
        }
        char formatted[browser_http::max_url + 1]{};
        if (!format_location(target, formatted, sizeof(formatted))) {
            error = QStringLiteral("HTTP response origin rejected"); return false;
        }
        location = QString::fromLatin1(formatted);
        bytes = response_bytes.mid(static_cast<qsizetype>(response.body_offset), static_cast<qsizetype>(response.body_length));
        const auto digest = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
        std::printf("BROWSER_%s status=%u bytes=%lld sha256=%s\n", secure ? "HTTPS" : "HTTP", response.status,
                    static_cast<long long>(bytes.size()), digest.constData());
        return true;
    }
};
}
