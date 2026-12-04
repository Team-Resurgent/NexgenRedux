#include "net/net.h"
#include "base/log.h"
#include "net/secure.h"
#include "net/stream.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__EMSCRIPTEN__)
#include <emscripten.h>
#include <emscripten/fetch.h>

// Whether the page's own address can't be told from a url (0), or is plain (1) or secure (2).
EM_JS(int, nxPageReach, (const char* url), {
    try { new URL(UTF8ToString(url)); } catch (e) { return 0; }
    return location.protocol === 'https:' ? 2 : 1;
});
#endif

// Asking a web server for something, and reading its answer. On a worker thread, which may wait; in a browser, the
// browser asks, and its answer comes between frames.
namespace nx
{
    namespace
    {
        constexpr double kPatience = 15;   // with nothing happening

        bool sameWord(const char* a, const char* b, size_t length)
        {
            for (size_t i = 0; i < length; i++)
            {
                const char x = a[i] >= 'A' && a[i] <= 'Z' ? static_cast<char>(a[i] + 32) : a[i];
                if (x != b[i])
                {
                    return false;
                }
            }
            return true;
        }

        // Either kind of stream.
        class Stream : NonCopyable
        {
        public:
            explicit Stream(Fetch& fetch) : m_fetch(fetch) {}

            bool open(const UrlPlace& place)
            {
                m_secure = place.secure;
                return openStream(place, m_socket, m_tls, m_fetch.cancelled, kPatience, m_fetch.error);
            }

            bool send(const std::string& text) { return sendAll(m_socket, m_tls, m_secure, text.data(), text.size(), m_fetch.cancelled, kPatience); }

            // 0 at the end.
            size_t receive(char* data, size_t size)
            {
                if (m_secure)
                {
                    return m_tls.receive(data, size);
                }
                for (double waited = 0; waited < kPatience && !m_fetch.cancelled.load(); waited += 0.004)
                {
                    const size_t got = m_socket.receive(data, size);
                    if (got || m_socket.state() != TcpState::Open)
                    {
                        return got;
                    }
                    sleepMilliseconds(4);
                }
                return 0;
            }

        private:
            Fetch& m_fetch;
            TcpSocket m_socket;
            SecureStream m_tls;   // closed first
            bool m_secure = false;
        };

        struct Headers
        {
            long length = -1;
            bool chunked = false;
            std::string moved;
        };

        void readHeaders(const std::string& in, size_t end, Headers& out)
        {
            size_t line = in.find("\r\n") + 2;
            while (line < end + 2)
            {
                const size_t stop = in.find("\r\n", line);
                const char* text = in.c_str() + line;
                const size_t length = stop - line;
                const auto value = [&](size_t name)
                {
                    size_t from = name;
                    while (from < length && text[from] == ' ')
                    {
                        from++;
                    }
                    return std::string(text + from, length - from);
                };
                if (length > 15 && sameWord(text, "content-length:", 15))
                {
                    out.length = atol(value(15).c_str());
                }
                else if (length > 18 && sameWord(text, "transfer-encoding:", 18))
                {
                    out.chunked = value(18).find("chunked") != std::string::npos;
                }
                else if (length > 9 && sameWord(text, "location:", 9))
                {
                    out.moved = value(9);
                }
                line = stop + 2;
            }
        }

        // The pieces that have come whole, from at on, each after its length: added to out, and at moved past them.
        // Over once the last, empty, piece and the blank line after it have come. False if it isn't pieces at all.
        bool unchunk(const std::string& in, size_t& at, std::string& out, bool& over)
        {
            while (!over)
            {
                const size_t end = in.find("\r\n", at);
                if (end == std::string::npos)
                {
                    return true;   // its length hasn't all come yet
                }
                char* after = nullptr;
                const unsigned long size = strtoul(in.c_str() + at, &after, 16);
                if (after == in.c_str() + at)
                {
                    return false;
                }
                if (size == 0)
                {
                    // Any lines after it (trailers) end with a blank one.
                    over = in.find("\r\n\r\n", end) != std::string::npos;
                    return true;
                }
                const size_t from = end + 2;
                if (size > in.size() - from || in.size() - from - size < 2)
                {
                    return true;   // not all of it yet, or not the line's end after it
                }
                out.append(in, from, size);
                at = from + size + 2;
            }
            return true;
        }
    }

    bool httpFetch(Fetch& fetch)
    {
        std::string url = fetch.url;
        for (u32 moves = 0; moves < 6; moves++)
        {
            UrlPlace place;
            if (!parseUrl(url, "http://", "https://", place))
            {
                fetch.error = "not a web address";
                return false;
            }
            Stream stream(fetch);
            if (!stream.open(place))
            {
                return false;
            }
            char number[32] = "";
            if (place.port != (place.secure ? 443 : 80))
            {
                snprintf(number, sizeof(number), ":%u", static_cast<unsigned>(place.port));
            }
            std::string out = fetch.method + " " + place.path + " HTTP/1.1\r\nHost: " + place.host + number + "\r\nUser-Agent: Nexgen\r\nAccept: */*\r\nConnection: close\r\n";
            if (!fetch.sent.empty())
            {
                snprintf(number, sizeof(number), "%u", static_cast<unsigned>(fetch.sent.size()));
                out += "Content-Type: " + fetch.type + "\r\nContent-Length: " + number + "\r\n";
            }
            out += "\r\n" + fetch.sent;
            if (!stream.send(out))
            {
                fetch.error = "it stopped listening";
                return false;
            }
            std::string in;
            Headers headers;
            size_t body = 0;
            // A chunked answer is read into pieces as it comes: whole once its last has.
            std::string pieces;
            size_t piecesAt = 0;
            bool piecesOver = false;
            char buffer[4096];
            for (;;)
            {
                const size_t got = stream.receive(buffer, sizeof(buffer));
                if (got == 0)
                {
                    break;
                }
                in.append(buffer, got);
                if (in.size() > fetch.most + 65536)
                {
                    fetch.error = "the answer is too long";
                    return false;
                }
                if (body == 0)
                {
                    const size_t end = in.find("\r\n\r\n");
                    if (end == std::string::npos)
                    {
                        if (in.size() > 65536)
                        {
                            fetch.error = "that isn't a web server";
                            return false;
                        }
                        continue;
                    }
                    if (in.compare(0, 5, "HTTP/") != 0)
                    {
                        fetch.error = "that isn't a web server";
                        return false;
                    }
                    body = end + 4;
                    const size_t space = in.find(' ');
                    fetch.status = space < end ? atoi(in.c_str() + space + 1) : 0;
                    readHeaders(in, end, headers);
                    piecesAt = body;
                    fetch.expected.store(headers.length > 0 ? static_cast<u32>(headers.length) : 0, std::memory_order_relaxed);
                }
                fetch.received.store(static_cast<u32>(in.size() - body), std::memory_order_relaxed);
                const bool whole = !headers.chunked && headers.length >= 0 && in.size() >= body + static_cast<size_t>(headers.length);
                if (headers.chunked && !unchunk(in, piecesAt, pieces, piecesOver))
                {
                    fetch.error = "the answer was garbled";
                    return false;
                }
                if (whole || piecesOver)
                {
                    break;
                }
            }
            if (fetch.cancelled.load())
            {
                fetch.error = "called off";
                return false;
            }
            if (body == 0)
            {
                fetch.error = "the answer was cut short";
                return false;
            }
            if (fetch.status >= 300 && fetch.status < 400 && !headers.moved.empty())
            {
                if (headers.moved[0] == '/')
                {
                    const bool usual = place.port == (place.secure ? 443 : 80);
                    snprintf(number, sizeof(number), ":%u", static_cast<unsigned>(place.port));
                    headers.moved = std::string(place.secure ? "https://" : "http://") + place.host + (usual ? "" : number) + headers.moved;
                }
                // From what is secure, only to what is secure.
                if (place.secure && headers.moved.compare(0, 8, "https://") != 0)
                {
                    fetch.error = "it sends on to somewhere that isn't secure";
                    return false;
                }
                url = headers.moved;
                continue;
            }
            if (headers.chunked)
            {
                if (!piecesOver)
                {
                    fetch.error = "the answer was cut short";
                    return false;
                }
                fetch.text.swap(pieces);
            }
            else
            {
                fetch.text = in.substr(body);
                if (headers.length >= 0 && fetch.text.size() < static_cast<size_t>(headers.length))
                {
                    fetch.text.clear();
                    fetch.error = "the answer was cut short";
                    return false;
                }
            }
            return true;
        }
        fetch.error = "it sends on for ever";
        return false;
    }

#if defined(__EMSCRIPTEN__)
    int webReach(const std::string& url, const char* plain, const char* secure)
    {
        UrlPlace place;
        const int page = parseUrl(url, plain, secure, place) ? nxPageReach(url.c_str()) : 0;
        const bool here = place.host == "localhost" || place.host == "127.0.0.1" || (place.host.size() > 10 && place.host.compare(place.host.size() - 10, 10, ".localhost") == 0);
        return page == 0 ? 1 : page == 2 && !place.secure && !here ? 2 : 0;
    }

    Request::Request(Net& net, const char* url, const char* method, const std::string& body, const char* type)
    {
        if (!net.start())
        {
            return;
        }
        m_fetch = create<Fetch>(MemTag::General);
        if (m_fetch == nullptr)
        {
            return;
        }
        m_fetch->url = url;
        m_fetch->method = method;
        m_fetch->sent = body;
        m_fetch->type = type;
        const int reach = webReach(m_fetch->url, "http://", "https://");
        // The browser takes only a type of plain letters, and would stop the page for anything else.
        bool plain = true;
        for (const char c : m_fetch->type)
        {
            plain = plain && static_cast<u8>(c) >= 32 && static_cast<u8>(c) < 127;
        }
        if (reach != 0 || !plain)
        {
            m_fetch->error = !plain ? "that isn't a content type" : reach == 1 ? "not a web address" : "a page that is secure can't ask anything of http://";
            m_fetch->state.store(2, std::memory_order_release);
            return;
        }
        emscripten_fetch_attr_t attributes;
        emscripten_fetch_attr_init(&attributes);
        strncpy(attributes.requestMethod, method, sizeof(attributes.requestMethod) - 1);
        // Into memory, and never from or to the browser's own store.
        attributes.attributes = EMSCRIPTEN_FETCH_LOAD_TO_MEMORY | EMSCRIPTEN_FETCH_REPLACE;
        attributes.userData = m_fetch;
        const char* headers[] = { "Content-Type", m_fetch->type.c_str(), nullptr };
        if (!m_fetch->sent.empty())
        {
            attributes.requestHeaders = headers;
            attributes.requestData = m_fetch->sent.data();
            attributes.requestDataSize = m_fetch->sent.size();
        }
        // An answer, whatever its status; or none, which the browser doesn't say why of (nothing there, refused, or
        // not let through by the server for another site's page). None either once called off, unheard.
        const auto answered = [](emscripten_fetch_t* job)
        {
            Fetch* fetch = static_cast<Fetch*>(job->userData);
            if (fetch == nullptr)
            {
                return;
            }
            fetch->job = nullptr;
            fetch->status = job->status;
            if (job->status == 0)
            {
                fetch->error = "it could not be reached, or doesn't let pages from elsewhere ask";
            }
            else if (job->numBytes > fetch->most)
            {
                fetch->error = "the answer is too long";
            }
            else
            {
                fetch->text.assign(job->data, static_cast<size_t>(job->numBytes));
                fetch->received.store(static_cast<u32>(job->numBytes), std::memory_order_relaxed);
            }
            fetch->state.store(job->status != 0 && fetch->error[0] == 0 ? 1 : 2, std::memory_order_release);
            emscripten_fetch_close(job);
            letGo(fetch);
        };
        attributes.onsuccess = answered;
        attributes.onerror = answered;
        attributes.onprogress = [](emscripten_fetch_t* job)
        {
            Fetch* fetch = static_cast<Fetch*>(job->userData);
            if (fetch == nullptr)
            {
                return;
            }
            const u64 got = job->dataOffset + job->numBytes;
            fetch->received.store(static_cast<u32>(got), std::memory_order_relaxed);
            fetch->expected.store(static_cast<u32>(job->totalBytes), std::memory_order_relaxed);
            if (got > fetch->most || job->totalBytes > fetch->most)
            {
                job->userData = nullptr;
                fetch->job = nullptr;
                fetch->error = "the answer is too long";
                fetch->state.store(2, std::memory_order_release);
                emscripten_fetch_close(job);
                letGo(fetch);
            }
        };
        m_fetch->users.store(2);
        m_fetch->job = emscripten_fetch(&attributes, url);
        if (m_fetch->job == nullptr)
        {
            m_fetch->users.store(1);
            m_fetch->error = "the browser wouldn't ask";
            m_fetch->state.store(2, std::memory_order_release);
        }
    }

    Request::~Request()
    {
        if (m_fetch == nullptr)
        {
            return;
        }
        m_fetch->cancelled.store(true);
        if (emscripten_fetch_t* job = static_cast<emscripten_fetch_t*>(m_fetch->job))
        {
            // Called off: what the browser says of it, as it stops, goes unheard.
            job->userData = nullptr;
            m_fetch->job = nullptr;
            emscripten_fetch_close(job);
            letGo(m_fetch);
        }
        letGo(m_fetch);
    }

    // A page can't wait for the web in the middle of a frame: what a script wants from it, it asks for with Net::get.
    void webStop() {}

    bool webRead(const char* url, FileData& out)
    {
        (void)out;
        NX_WARN("%s: a browser can't wait for the web while loading; Net::get can ask for it", url);
        return false;
    }
#else
    namespace
    {
        Mutex g_webLock;
        Fetch* g_web[4] = {};
        bool g_webStarted = false, g_webStopped = false;
    }

    void webStop()
    {
        Lock lock(g_webLock);
        g_webStopped = true;
        for (Fetch* fetch : g_web)
        {
            if (fetch)
            {
                fetch->cancelled.store(true);
            }
        }
    }

    bool webRead(const char* url, FileData& out)
    {
        Fetch fetch;
        fetch.url = url;
        {
            Lock lock(g_webLock);
            if (g_webStopped)
            {
                return false;
            }
            g_webStarted = g_webStarted || netStart();
            for (Fetch*& slot : g_web)
            {
                if (slot == nullptr)
                {
                    slot = &fetch;
                    break;
                }
            }
        }
        const bool ok = g_webStarted && httpFetch(fetch) && fetch.status == 200;
        {
            Lock lock(g_webLock);
            for (Fetch*& slot : g_web)
            {
                slot = slot == &fetch ? nullptr : slot;
            }
        }
        if (!ok)
        {
            NX_WARN("%s: %s", url, fetch.error[0] ? fetch.error : "the server refused");
            return false;
        }
        u8* data = static_cast<u8*>(memAlloc(fetch.text.size() + 1, MemTag::General));
        if (data == nullptr)
        {
            return false;
        }
        memcpy(data, fetch.text.data(), fetch.text.size());
        out.take(data, fetch.text.size());
        return true;
    }
#endif
}
