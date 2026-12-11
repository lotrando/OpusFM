// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika

#include "linkfetch.hpp"

#include <libsoup/soup.h>
#include <string.h>
#include <strings.h>

#include <memory>
#include <vector>

namespace tc {

#ifdef TOXCHAT_TESTING
static bool g_testing_allow_local = false;
void testing_allow_local(bool on) { g_testing_allow_local = on; }
#endif

// Smí se na tuto adresu sáhnout? V ostré aplikaci platí is_private_address beze zbytku.
// V testovací sestavě (TOXCHAT_TESTING) se navíc povolí jen loopback; ostatní lokální rozsahy zůstávají zakázané.
static bool ip_blocked(const std::string& ip) {
    if (!is_private_address(ip)) return false;
#ifdef TOXCHAT_TESTING
    if (g_testing_allow_local) {
        GInetAddress* a = g_inet_address_new_from_string(ip.c_str());
        const bool loopback = a && g_inet_address_get_is_loopback(a);
        if (a) g_object_unref(a);
        if (loopback) return false;
    }
#endif
    return true;
}

namespace {

#ifdef TOXCHAT_TESTING
inline bool allow_local() { return g_testing_allow_local; }
#else
inline constexpr bool allow_local() { return false; }
#endif

const int kTimeoutSec = 8;
const int kJobTimeoutMs = 15000;
const int kMaxRedirects = 5;
const size_t kMaxHtml = 512 * 1024;
const size_t kMaxImage = 3 * 1024 * 1024;

const char* kUaBrowser =
    "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/124.0 Safari/537.36";
const char* kUaBot = "Mozilla/5.0 (compatible; Twitterbot/1.0)";
const char* kAcceptHtml = "text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8";
const char* kAcceptImage = "image/avif,image/webp,image/png,image/jpeg,image/*;q=0.8";

bool private_v4(const guint8* b) {
    if (b[0] == 0 || b[0] >= 240) return true;
    if (b[0] == 100 && b[1] >= 64 && b[1] <= 127) return true;     // CGNAT
    return false;
}

// ───────────────────────── jeden HTTP GET s kontrolou každého skoku ─────────────────────────

struct HttpResult {
    bool ok = false;               // spojení i čtení proběhlo (status může být i 404)
    int status = 0;
    std::string content_type;
    std::string body;
    std::string error;
};

struct HttpGet : std::enable_shared_from_this<HttpGet> {
    SoupSession* session = nullptr;    // nevlastní
    GCancellable* cancel = nullptr;    // nevlastní
    std::string accept, ua;
    size_t max_bytes = 0;
    bool stop_at_head = false;
    int hops = 0;
    std::function<void(HttpResult)> done;

    SoupMessage* msg = nullptr;
    GInputStream* stream = nullptr;
    HttpResult res;
    bool finished = false;

    ~HttpGet() {
        if (stream) g_object_unref(stream);
        if (msg) g_object_unref(msg);
    }

    void finish(bool ok, const std::string& err) {
        if (finished) return;
        finished = true;
        res.ok = ok;
        res.error = err;
        if (stream) {
            g_input_stream_close(stream, nullptr, nullptr);
        }
        auto cb = std::move(done);
        HttpResult r = std::move(res);
        if (cb) cb(std::move(r));
    }

    void step(const std::string& url) {
        const std::string reason = url_block_reason(url);
        if (!reason.empty()) return finish(false, reason);
        GUri* uri = g_uri_parse(url.c_str(), G_URI_FLAGS_PARSE_RELAXED, nullptr);
        if (!uri) return finish(false, "invalid address");
        const std::string host = g_uri_get_host(uri) ? g_uri_get_host(uri) : "";
        g_uri_unref(uri);

        // DNS: každá odpověď se zkontroluje, než se na ni sáhne (literální IP se kontrolovala už v url_block_reason)
        resolve_and_send(url, host);
    }

    struct ResolveCtx {
        std::shared_ptr<HttpGet> self;
        std::string url;
    };

    void resolve_and_send(const std::string& url, const std::string& host) {
        auto* ctx = new ResolveCtx{shared_from_this(), url};
        g_resolver_lookup_by_name_async(
            g_resolver_get_default(), host.c_str(), cancel,
            [](GObject*, GAsyncResult* r, gpointer data) {
                std::unique_ptr<ResolveCtx> c(static_cast<ResolveCtx*>(data));
                GError* err = nullptr;
                GList* addrs = g_resolver_lookup_by_name_finish(g_resolver_get_default(), r, &err);
                if (err) {
                    const bool cancelled = g_error_matches(err, G_IO_ERROR, G_IO_ERROR_CANCELLED);
                    g_error_free(err);
                    return c->self->finish(false, cancelled ? "interrupted" : "the address could not be resolved");
                }
                bool blocked = false;
                for (GList* l = addrs; l; l = l->next) {
                    gchar* s = g_inet_address_to_string(G_INET_ADDRESS(l->data));
                    blocked = blocked || ip_blocked(s);
                    g_free(s);
                }
                g_resolver_free_addresses(addrs);
                if (blocked) return c->self->finish(false, "the address points into the local network (blocked)");
                c->self->send(c->url);
            },
            ctx);
    }

    void send(const std::string& url) {
        if (msg) {
            g_object_unref(msg);
            msg = nullptr;
        }
        msg = soup_message_new("GET", url.c_str());
        if (!msg) return finish(false, "invalid address");
        SoupMessageHeaders* h = soup_message_get_request_headers(msg);
        soup_message_headers_replace(h, "User-Agent", ua.c_str());
        soup_message_headers_replace(h, "Accept", accept.c_str());
        soup_message_headers_replace(h, "Accept-Language", "cs,en;q=0.8");
        soup_message_add_flags(msg, SOUP_MESSAGE_NO_REDIRECT);      // přesměrování řešíme sami a kontrolujeme je

        auto* keep = new std::shared_ptr<HttpGet>(shared_from_this());
        soup_session_send_async(
            session, msg, G_PRIORITY_DEFAULT, cancel,
            [](GObject* src, GAsyncResult* r, gpointer data) {
                std::unique_ptr<std::shared_ptr<HttpGet>> keep(static_cast<std::shared_ptr<HttpGet>*>(data));
                (*keep)->on_sent(SOUP_SESSION(src), r);
            },
            keep);
    }

    void on_sent(SoupSession* s, GAsyncResult* r) {
        GError* err = nullptr;
        GInputStream* in = soup_session_send_finish(s, r, &err);
        if (!in) {
            std::string why = err && g_error_matches(err, G_IO_ERROR, G_IO_ERROR_CANCELLED) ? "interrupted"
                              : err && g_error_matches(err, G_IO_ERROR, G_IO_ERROR_TIMED_OUT) ? "timeout"
                              : "the connection failed";
            if (err) g_error_free(err);
            return finish(false, why);
        }
        if (stream) g_object_unref(stream);
        stream = in;
        res.status = static_cast<int>(soup_message_get_status(msg));

        if (res.status >= 300 && res.status < 400) {
            const char* loc = soup_message_headers_get_one(soup_message_get_response_headers(msg), "Location");
            if (!loc || ++hops > kMaxRedirects) return finish(false, "too many redirects");
            GUri* cur = soup_message_get_uri(msg);
            gchar* abs = cur ? g_uri_to_string(cur) : nullptr;
            gchar* resolved = abs ? g_uri_resolve_relative(abs, loc, G_URI_FLAGS_PARSE_RELAXED, nullptr) : nullptr;
            g_free(abs);
            abs = resolved;
            if (!abs) return finish(false, "invalid redirect");
            std::string next = abs;
            g_free(abs);
            g_input_stream_close(stream, nullptr, nullptr);
            return step(next);      // další skok projde znovu celou kontrolou (schéma, port, DNS, lokální síť)
        }
        const char* ct = soup_message_headers_get_content_type(soup_message_get_response_headers(msg), nullptr);
        res.content_type = ct ? ct : "";
        if (res.status != 200) {
            res.ok = true;
            return finish(true, "");
        }
        read_more();
    }

    void read_more() {
        auto* keep = new std::shared_ptr<HttpGet>(shared_from_this());
        g_input_stream_read_bytes_async(
            stream, 16384, G_PRIORITY_DEFAULT, cancel,
            [](GObject* src, GAsyncResult* r, gpointer data) {
                std::unique_ptr<std::shared_ptr<HttpGet>> keep(static_cast<std::shared_ptr<HttpGet>*>(data));
                HttpGet* self = keep->get();
                GError* err = nullptr;
                GBytes* b = g_input_stream_read_bytes_finish(G_INPUT_STREAM(src), r, &err);
                if (err) {
                    g_error_free(err);
                    return self->finish(false, "reading the answer failed");
                }
                gsize n = 0;
                const char* p = static_cast<const char*>(g_bytes_get_data(b, &n));
                const size_t before = self->res.body.size();
                if (n > 0) self->res.body.append(p, n);
                g_bytes_unref(b);
                if (n == 0) return self->finish(true, "");
                if (self->res.body.size() >= self->max_bytes) {
                    if (self->stop_at_head || self->res.content_type.rfind("image/", 0) != 0) {
                        self->res.body.resize(self->max_bytes);
                        return self->finish(true, "");
                    }
                    return self->finish(false, "too big");     // obrázek nad limit se nezkracuje
                }
                if (self->stop_at_head) {
                    const size_t from = before > 7 ? before - 7 : 0;
                    if (strcasestr(self->res.body.c_str() + from, "</head>")) return self->finish(true, "");
                }
                self->read_more();
            },
            keep);
    }
};

// ───────────────────────── celý náhled ─────────────────────────

struct Job : std::enable_shared_from_this<Job> {
    PreviewCallback cb;
    SoupSession* session = nullptr;
    GCancellable* cancel = nullptr;
    guint timeout_id = 0;
    std::vector<std::string> candidates;
    size_t cand = 0;
    int ua_idx = 0;
    std::string last_error;
    bool done = false;

    ~Job() {
        if (timeout_id) g_source_remove(timeout_id);
        if (cancel) g_object_unref(cancel);
        if (session) {
            soup_session_abort(session);           // close its connections first (a warning of libsoup otherwise)
            g_object_unref(session);
        }
    }

    void finish(bool ok, LinkPreview p, const std::string& err) {
        if (done) return;
        done = true;
        if (timeout_id) {
            g_source_remove(timeout_id);
            timeout_id = 0;
        }
        g_cancellable_cancel(cancel);
        auto c = std::move(cb);
        if (c) c(ok, std::move(p), err);
    }

    void fail(const std::string& err) {
        LinkPreview empty;
        finish(false, std::move(empty), err);
    }

    void try_next() {
        if (cand >= candidates.size()) return fail(last_error.empty() ? "could not be loaded" : last_error);
        ua_idx = 0;
        request_page(candidates[cand]);
    }

    void request_page(const std::string& url) {
        auto get = std::make_shared<HttpGet>();
        get->session = session;
        get->cancel = cancel;
        get->accept = kAcceptHtml;
        get->ua = ua_idx == 0 ? kUaBrowser : kUaBot;
        get->max_bytes = kMaxHtml;
        get->stop_at_head = true;
        auto self = shared_from_this();
        get->done = [self, url](HttpResult r) { self->on_page(url, std::move(r)); };
        get->step(url);
    }

    void on_page(const std::string& url, HttpResult r) {
        if (done) return;
        if (!r.ok) {
            last_error = r.error;
            cand++;
            return try_next();
        }
        if (r.status != 200) {
            last_error = "HTTP " + std::to_string(r.status);
            if (r.status >= 400 && ua_idx == 0) {       // některé weby pustí jen "bota" (Twitterbot)
                ua_idx = 1;
                return request_page(url);
            }
            cand++;
            return try_next();
        }
        const bool html = r.content_type.empty() || r.content_type.find("html") != std::string::npos ||
                          r.content_type.find("xml") != std::string::npos;
        OgData og;
        if (!html || !parse_html(r.body, url, &og)) {
            last_error = "the page has no preview";
            cand++;
            return try_next();
        }
        if (og.image_url.empty()) {
            LinkPreview p;
            p.og = og;
            return finish(true, std::move(p), "");
        }
        auto get = std::make_shared<HttpGet>();
        get->session = session;
        get->cancel = cancel;
        get->accept = kAcceptImage;
        get->ua = kUaBrowser;
        get->max_bytes = kMaxImage;
        auto self = shared_from_this();
        get->done = [self, og](HttpResult ir) {
            LinkPreview p;
            p.og = og;
            // obrázek je jen bonus: když se nezdaří, zůstane náhled s textem
            if (ir.ok && ir.status == 200 && ir.content_type.rfind("image/", 0) == 0 && !ir.body.empty())
                p.image = g_bytes_new(ir.body.data(), ir.body.size());
            self->finish(true, std::move(p), "");
        };
        get->step(og.image_url);
    }
};

}  // namespace

bool is_private_address(const std::string& ip) {
    GInetAddress* a = g_inet_address_new_from_string(ip.c_str());
    if (!a) return true;       // co nejde přečíst, to nepustit
    bool priv = g_inet_address_get_is_any(a) || g_inet_address_get_is_loopback(a) ||
                g_inet_address_get_is_link_local(a) || g_inet_address_get_is_site_local(a) ||
                g_inet_address_get_is_multicast(a);
    if (!priv) {
        const guint8* b = g_inet_address_to_bytes(a);
        const gsize size = g_inet_address_get_native_size(a);
        if (size == 4) {
            priv = private_v4(b);
        } else if (size == 16) {
            if ((b[0] & 0xFE) == 0xFC) priv = true;      // fc00::/7
            // IPv4 v IPv6 (::ffff:a.b.c.d) – posoudit podle vložené IPv4
            bool mapped = true;
            for (int i = 0; i < 10; i++) mapped = mapped && b[i] == 0;
            if (mapped && b[10] == 0xFF && b[11] == 0xFF) {
                GInetAddress* v4 = g_inet_address_new_from_bytes(b + 12, G_SOCKET_FAMILY_IPV4);
                gchar* s = g_inet_address_to_string(v4);
                priv = is_private_address(s);
                g_free(s);
                g_object_unref(v4);
            }
        }
    }
    g_object_unref(a);
    return priv;
}

std::string url_block_reason(const std::string& url) {
    GUri* u = g_uri_parse(url.c_str(), G_URI_FLAGS_PARSE_RELAXED, nullptr);
    if (!u) return "invalid address";
    std::string reason;
    const std::string scheme = g_uri_get_scheme(u) ? g_uri_get_scheme(u) : "";
    const std::string host = g_uri_get_host(u) ? g_uri_get_host(u) : "";
    const int port = g_uri_get_port(u);
    if (scheme != "http" && scheme != "https") reason = "unsupported protocol";
    else if (host.empty()) reason = "invalid address";
    else if (g_uri_get_userinfo(u) != nullptr || g_uri_get_user(u) != nullptr) reason = "the address contains login data";
    else if (port != -1 && port != 80 && port != 443 && !allow_local()) reason = "port not allowed";
    else if (g_hostname_is_ip_address(host.c_str()) && ip_blocked(host)) reason = "the address points into the local network (blocked)";
    g_uri_unref(u);
    return reason;
}

void fetch_link_preview(const std::string& raw_url, PreviewCallback cb) {
    auto job = std::make_shared<Job>();
    job->cb = std::move(cb);
    job->session = soup_session_new();
    soup_session_set_timeout(job->session, kTimeoutSec);
    soup_session_set_idle_timeout(job->session, kTimeoutSec);
    job->cancel = g_cancellable_new();

    const std::string url = url_to_ascii(raw_url);
    // http:// se zkusí nejdřív přes https (shodně s Androidem), pak teprve nešifrovaně
    // (testovací sestava s lokálním http serverem https nezkouší, protože TLS proti čistému http visí do timeoutu)
    if (url.rfind("http://", 0) == 0 && !allow_local()) job->candidates = {"https://" + url.substr(7), url};
    else job->candidates = {url};

    // Celkový limit. Zdroj drží vlastní kopii shared_ptr a uvolní ji při odstranění (g_source_remove v Job::finish
    // i při doběhnutí), takže Job žije přesně do konce a nevzniká cyklus.
    job->timeout_id = g_timeout_add_full(G_PRIORITY_DEFAULT, kJobTimeoutMs, [](gpointer d) -> gboolean {
        auto* k = static_cast<std::shared_ptr<Job>*>(d);
        (*k)->timeout_id = 0;
        (*k)->fail("timeout");
        return G_SOURCE_REMOVE;
    }, new std::shared_ptr<Job>(job), [](gpointer d) { delete static_cast<std::shared_ptr<Job>*>(d); });
    // opožděné spuštění: callback nikdy nesmí běžet synchronně uvnitř volajícího
    g_idle_add_full(G_PRIORITY_DEFAULT, [](gpointer d) -> gboolean {
        auto* k = static_cast<std::shared_ptr<Job>*>(d);
        std::shared_ptr<Job> j = *k;
        delete k;
        j->try_next();
        return G_SOURCE_REMOVE;
    }, new std::shared_ptr<Job>(job), nullptr);
}

}  // namespace tc
