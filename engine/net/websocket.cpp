#include "net/websocket.h"
#include "base/log.h"
#include "net/secure.h"
#include "net/socket.h"
#include "net/stream.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(__EMSCRIPTEN__)
#include <emscripten/websocket.h>
#endif

// RFC 6455, as a client: an HTTP upgrade, then frames. What the client sends is masked; what comes is not.
namespace nx
{
#if defined(__EMSCRIPTEN__)
    // In a browser, the browser's own WebSocket: it connects, and its messages come, between frames.
    namespace
    {
        constexpr size_t kMostMessage = 4 * 1024 * 1024;
        constexpr size_t kMostWaiting = 16 * 1024 * 1024;

        using State = WebSocket::State;
        using Shared = WebSocket::Shared;

        void fail(Shared& s, const std::string& why)
        {
            if (s.error.empty() && !s.closing.load())
            {
                s.error = why;
            }
            s.state.store(static_cast<int>(State::Closed), std::memory_order_release);
        }

        void addMessage(std::string& to, const char* data, size_t size)
        {
            const u32 length = static_cast<u32>(size);
            const char sizeBytes[4] = { static_cast<char>(length), static_cast<char>(length >> 8), static_cast<char>(length >> 16), static_cast<char>(length >> 24) };
            to.append(sizeBytes, 4);
            to.append(data, size);
        }

        // As text if it is UTF-8 with no zero in it, as the browser sends text; as bytes, unchanged, if not.
        bool sendNow(int socket, const std::string& text)
        {
            bool utf8 = true;
            for (size_t i = 0; i < text.size() && utf8;)
            {
                const u8 c = static_cast<u8>(text[i]);
                const size_t more = c == 0 ? 9 : c < 0x80 ? 0 : c >= 0xC2 && c < 0xE0 ? 1 : c >= 0xE0 && c < 0xF0 ? 2 : c >= 0xF0 && c < 0xF5 ? 3 : 9;
                utf8 = more < 9 && i + more < text.size();
                for (size_t j = 1; utf8 && j <= more; j++)
                {
                    utf8 = (static_cast<u8>(text[i + j]) & 0xC0) == 0x80;
                }
                i += more + 1;
            }
            const EMSCRIPTEN_RESULT r = utf8 ? emscripten_websocket_send_utf8_text(socket, text.c_str()) : emscripten_websocket_send_binary(socket, const_cast<char*>(text.data()), static_cast<u32>(text.size()));
            return r == EMSCRIPTEN_RESULT_SUCCESS;
        }

        bool opened(int, const EmscriptenWebSocketOpenEvent* event, void* user)
        {
            Shared& s = *static_cast<Shared*>(user);
            s.state.store(static_cast<int>(State::Open), std::memory_order_release);
            // What was written while it connected.
            for (size_t at = 0; at + 4 <= s.outgoing.size();)
            {
                const u32 length = static_cast<u32>(static_cast<u8>(s.outgoing[at])) | static_cast<u32>(static_cast<u8>(s.outgoing[at + 1])) << 8 |
                                   static_cast<u32>(static_cast<u8>(s.outgoing[at + 2])) << 16 | static_cast<u32>(static_cast<u8>(s.outgoing[at + 3])) << 24;
                sendNow(event->socket, s.outgoing.substr(at + 4, length));
                at += 4 + length;
            }
            s.outgoing.clear();
            return true;
        }

        bool heard(int, const EmscriptenWebSocketMessageEvent* event, void* user)
        {
            Shared& s = *static_cast<Shared*>(user);
            if (s.state.load() == static_cast<int>(State::Closed))
            {
                return true;
            }
            // Text comes with a zero after it.
            const size_t size = event->isText && event->numBytes ? event->numBytes - 1 : event->numBytes;
            const char* why = size > kMostMessage ? "a message too large" : s.incoming.size() - s.read + 4 + size > kMostWaiting ? "messages came faster than they were read" : nullptr;
            if (why)
            {
                fail(s, why);
                emscripten_websocket_close(event->socket, 1000, nullptr);
                return true;
            }
            addMessage(s.incoming, reinterpret_cast<const char*>(event->data), size);
            return true;
        }

        bool ended(int, const EmscriptenWebSocketCloseEvent* event, void* user)
        {
            Shared& s = *static_cast<Shared*>(user);
            if (s.state.load() == static_cast<int>(State::Connecting))
            {
                fail(s, "it could not be reached");
                return true;
            }
            std::string why = "the server closed it";
            if (event->code != 1000 && event->code != 1005)
            {
                why += " (" + std::to_string(event->code) + (event->reason[0] ? std::string(": ") + event->reason : std::string()) + ")";
            }
            fail(s, why);
            return true;
        }
    }

    WebSocket::WebSocket(const char* url)
    {
        m_shared = create<Shared>(MemTag::General);
        if (m_shared == nullptr)
        {
            return;
        }
        m_shared->url = url ? url : "";
        const int reach = webReach(m_shared->url, "ws://", "wss://");
        if (reach != 0)
        {
            fail(*m_shared, reach == 1 ? "not a ws:// or wss:// address" : "a page that is secure can only open wss://");
            return;
        }
        EmscriptenWebSocketCreateAttributes attributes;
        emscripten_websocket_init_create_attributes(&attributes);
        attributes.url = m_shared->url.c_str();
        attributes.createOnMainThread = true;
        const EMSCRIPTEN_WEBSOCKET_T socket = emscripten_websocket_new(&attributes);
        if (socket <= 0)
        {
            fail(*m_shared, "this browser has no WebSockets");
            return;
        }
        m_shared->socket = socket;
        emscripten_websocket_set_onopen_callback(socket, m_shared, opened);
        emscripten_websocket_set_onmessage_callback(socket, m_shared, heard);
        emscripten_websocket_set_onclose_callback(socket, m_shared, ended);
    }

    WebSocket::~WebSocket()
    {
        if (m_shared)
        {
            close();
            if (m_shared->socket > 0)
            {
                emscripten_websocket_delete(m_shared->socket);   // and none of its events are heard after
            }
            destroy(m_shared);
        }
    }

    bool WebSocket::send(const std::string& text)
    {
        if (m_shared == nullptr || state() == State::Closed || m_shared->closing.load())
        {
            return false;
        }
        if (state() == State::Connecting)
        {
            addMessage(m_shared->outgoing, text.data(), text.size());
            return true;
        }
        return sendNow(m_shared->socket, text);
    }

    // Goodbye said, and closed at once: the browser finishes it.
    void WebSocket::close()
    {
        if (m_shared == nullptr || m_shared->closing.exchange(true))
        {
            return;
        }
        if (m_shared->socket > 0 && state() != State::Closed)
        {
            emscripten_websocket_close(m_shared->socket, 1000, nullptr);
        }
        m_shared->state.store(static_cast<int>(State::Closed), std::memory_order_release);
    }
#else
    namespace
    {
        constexpr double kPatience = 15;
        constexpr size_t kMostMessage = 4 * 1024 * 1024;
        constexpr size_t kMostFrame = kMostMessage + 14;          // the largest message with the most a header can be
        constexpr size_t kMostAnswer = 64 * 1024;                 // the upgrade's answer, as HTTP's headers are kept to
        constexpr size_t kMostWaiting = 16 * 1024 * 1024;         // messages come but not yet read by the game

        // Mask keys and the upgrade's key, which RFC 6455 wants nobody to be able to guess: from the system, a few
        // hundred bytes at a time. The game's thread and every socket's ask, so it is locked.
        Mutex g_randomLock;
        u8 g_random[256];
        size_t g_randomLeft = 0;
        u32 g_weak = 0x2545F491u;   // only if the system has none to give

        u32 randomBits()
        {
            Lock hold(g_randomLock);
            if (g_randomLeft < 4)
            {
                if (!secureRandom(g_random, sizeof(g_random)))
                {
                    // Far weaker: a shift register stirred by where things are and when. Better than nothing.
                    g_weak ^= static_cast<u32>(reinterpret_cast<uintptr_t>(&hold)) ^ static_cast<u32>(clock());
                    for (size_t i = 0; i < sizeof(g_random); i += 4)
                    {
                        g_weak ^= g_weak << 13;
                        g_weak ^= g_weak >> 17;
                        g_weak ^= g_weak << 5;
                        memcpy(g_random + i, &g_weak, 4);
                    }
                }
                g_randomLeft = sizeof(g_random);
            }
            g_randomLeft -= 4;
            u32 bits;
            memcpy(&bits, g_random + g_randomLeft, 4);
            return bits;
        }

        std::string base64(const u8* data, size_t size)
        {
            static const char kDigits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
            std::string out;
            for (size_t i = 0; i < size; i += 3)
            {
                const u32 n = (static_cast<u32>(data[i]) << 16) | (i + 1 < size ? static_cast<u32>(data[i + 1]) << 8 : 0) | (i + 2 < size ? data[i + 2] : 0);
                out += kDigits[(n >> 18) & 63];
                out += kDigits[(n >> 12) & 63];
                out += i + 1 < size ? kDigits[(n >> 6) & 63] : '=';
                out += i + 2 < size ? kDigits[n & 63] : '=';
            }
            return out;
        }

        // A frame from the client: final, of a kind, masked.
        std::string frame(int kind, const std::string& payload)
        {
            std::string out;
            out += static_cast<char>(0x80 | kind);
            const size_t n = payload.size();
            if (n < 126)
            {
                out += static_cast<char>(0x80 | n);
            }
            else if (n < 65536)
            {
                out += static_cast<char>(0x80 | 126);
                out += static_cast<char>(n >> 8);
                out += static_cast<char>(n & 0xFF);
            }
            else
            {
                out += static_cast<char>(0x80 | 127);
                for (int i = 7; i >= 0; i--)
                {
                    out += static_cast<char>((static_cast<u64>(n) >> (i * 8)) & 0xFF);
                }
            }
            const u32 key = randomBits();
            const u8 mask[4] = { static_cast<u8>(key), static_cast<u8>(key >> 8), static_cast<u8>(key >> 16), static_cast<u8>(key >> 24) };
            out.append(reinterpret_cast<const char*>(mask), 4);
            for (size_t i = 0; i < n; i++)
            {
                out += static_cast<char>(payload[i] ^ mask[i & 3]);
            }
            return out;
        }

        // Either kind of stream, never waiting to read. Whatever it waits for, it stops waiting once closing is set,
        // so the game, letting go of the WebSocket, isn't kept waiting while it connects or sends.
        struct Stream
        {
            TcpSocket socket;
            SecureStream tls;
            bool secure = false;
            const std::atomic<bool>* closing = nullptr;

            bool open(const UrlPlace& place, const std::atomic<bool>& stop, std::string& error)
            {
                closing = &stop;
                secure = place.secure;
                const char* why = "";
                if (!openStream(place, socket, tls, stop, kPatience, why))
                {
                    error = why;
                    return false;
                }
                return true;
            }

            bool send(const std::string& text) { return sendAll(socket, tls, secure, text.data(), text.size(), *closing, kPatience); }

            // What has come, if anything, until into holds most (the rest waits in the socket); false once it has
            // ended.
            bool take(std::string& into, size_t most)
            {
                char buffer[8192];
                while (into.size() < most)
                {
                    bool ended = false;
                    const size_t got = secure ? tls.receiveNow(buffer, sizeof(buffer), ended) : socket.receive(buffer, sizeof(buffer));
                    if (got == 0)
                    {
                        return secure ? !ended : socket.state() == TcpState::Open;
                    }
                    into.append(buffer, got);
                }
                return true;
            }
        };
    }

    WebSocket::WebSocket(const char* url)
    {
        m_shared = create<Shared>(MemTag::General);
        if (m_shared == nullptr)
        {
            return;
        }
        m_shared->url = url ? url : "";
        m_net = netStart();
        m_thread = startThread(run, m_shared, ThreadPriority::Normal);
        if (!m_thread)
        {
            m_shared->error = "no thread to talk on";
            m_shared->state.store(static_cast<int>(State::Closed), std::memory_order_release);
        }
    }

    WebSocket::~WebSocket()
    {
        if (m_shared)
        {
            m_shared->closing.store(true);
            if (m_thread)
            {
                joinThread(m_thread);
            }
            destroy(m_shared);
        }
        if (m_net)
        {
            netStop();
        }
    }

    bool WebSocket::send(const std::string& text)
    {
        if (m_shared == nullptr || state() == State::Closed || m_shared->closing.load())
        {
            return false;
        }
        Lock hold(m_shared->lock);
        m_shared->outgoing += frame(1, text);
        return true;
    }

    void WebSocket::close()
    {
        if (m_shared)
        {
            m_shared->closing.store(true);
        }
    }

    void WebSocket::run(void* data)
    {
        Shared& s = *static_cast<Shared*>(data);
        const auto fail = [&](const char* why)
        {
            Lock hold(s.lock);
            if (s.error.empty() && !s.closing.load())
            {
                s.error = why;
            }
            s.state.store(static_cast<int>(State::Closed), std::memory_order_release);
        };
        UrlPlace place;
        if (!parseUrl(s.url, "ws://", "wss://", place))
        {
            fail("not a ws:// or wss:// address");
            return;
        }
        Stream stream;
        std::string why;
        if (!stream.open(place, s.closing, why))
        {
            fail(why.c_str());
            return;
        }
        // The upgrade.
        u8 nonce[16];
        for (u32 i = 0; i < 16; i += 4)
        {
            const u32 r = randomBits();
            memcpy(nonce + i, &r, 4);
        }
        char port[16] = "";
        if (place.port != (place.secure ? 443 : 80))
        {
            snprintf(port, sizeof(port), ":%u", static_cast<unsigned>(place.port));
        }
        const std::string hello = "GET " + place.path + " HTTP/1.1\r\nHost: " + place.host + port + "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: " +
                                  base64(nonce, 16) + "\r\nSec-WebSocket-Version: 13\r\nUser-Agent: Nexgen\r\n\r\n";
        if (!stream.send(hello))
        {
            fail("it could not be reached");
            return;
        }
        std::string in;
        size_t headers = std::string::npos;
        for (double waited = 0; headers == std::string::npos; waited += 0.004)
        {
            if (!stream.take(in, kMostAnswer) || waited > kPatience || s.closing.load())
            {
                fail(s.closing.load() ? "closed" : "no answer");
                return;
            }
            headers = in.find("\r\n\r\n");
            if (headers == std::string::npos)
            {
                if (in.size() >= kMostAnswer)
                {
                    fail("an answer too long");
                    return;
                }
                sleepMilliseconds(4);
            }
        }
        if (in.compare(0, 12, "HTTP/1.1 101") != 0)
        {
            const size_t line = in.find("\r\n");
            Lock hold(s.lock);
            s.error = "refused: " + in.substr(0, line);
            s.state.store(static_cast<int>(State::Closed), std::memory_order_release);
            return;
        }
        in.erase(0, headers + 4);
        s.state.store(static_cast<int>(State::Open), std::memory_order_release);

        std::string message;     // of frames that continue
        bool sentClose = false;
        for (;;)
        {
            // What the game has written.
            std::string out;
            {
                Lock hold(s.lock);
                out.swap(s.outgoing);
            }
            if (s.closing.load() && !sentClose)
            {
                out += frame(8, std::string("\x03\xE8", 2));   // 1000: done with
                sentClose = true;
            }
            if (!out.empty() && !stream.send(out))
            {
                fail("the connection broke");
                return;
            }
            if (sentClose)
            {
                // Its own close, a little while, and then whatever it is doing.
                for (u32 i = 0; i < 50 && stream.take(in, kMostFrame); i++)
                {
                    sleepMilliseconds(4);
                }
                s.state.store(static_cast<int>(State::Closed), std::memory_order_release);
                return;
            }
            const size_t before = in.size();
            // No more than a whole frame of the largest kind is taken before what has come is read into messages.
            if (!stream.take(in, kMostFrame))
            {
                fail("the server closed it");
                return;
            }
            // Each whole frame.
            for (;;)
            {
                if (in.size() < 2)
                {
                    break;
                }
                const u8 b0 = static_cast<u8>(in[0]), b1 = static_cast<u8>(in[1]);
                size_t at = 2;
                u64 n = b1 & 0x7F;
                if (n == 126)
                {
                    if (in.size() < 4)
                    {
                        break;
                    }
                    n = static_cast<u64>(static_cast<u8>(in[2])) << 8 | static_cast<u8>(in[3]);
                    at = 4;
                }
                else if (n == 127)
                {
                    if (in.size() < 10)
                    {
                        break;
                    }
                    n = 0;
                    for (int i = 0; i < 8; i++)
                    {
                        n = n << 8 | static_cast<u8>(in[2 + i]);
                    }
                    at = 10;
                }
                const bool masked = (b1 & 0x80) != 0;
                if (n > kMostMessage)
                {
                    fail("a message too large");
                    return;
                }
                if (in.size() < at + (masked ? 4 : 0) + n)
                {
                    break;
                }
                std::string payload = in.substr(at + (masked ? 4 : 0), static_cast<size_t>(n));
                if (masked)
                {
                    for (size_t i = 0; i < payload.size(); i++)
                    {
                        payload[i] = static_cast<char>(payload[i] ^ in[at + (i & 3)]);
                    }
                }
                in.erase(0, at + (masked ? 4 : 0) + static_cast<size_t>(n));
                const int kind = b0 & 0x0F;
                const bool last = (b0 & 0x80) != 0;
                if (kind == 8)
                {
                    stream.send(frame(8, payload.substr(0, 2)));
                    fail("the server closed it");
                    return;
                }
                if (kind == 9)
                {
                    stream.send(frame(10, payload));
                    continue;
                }
                if (kind == 10)
                {
                    continue;
                }
                message += payload;
                if (message.size() > kMostMessage)
                {
                    fail("a message too large");
                    return;
                }
                if (last)
                {
                    Lock hold(s.lock);
                    // Messages coming faster than the game reads them, for long, close it rather than fill memory.
                    if (s.incoming.size() - s.read + 4 + message.size() > kMostWaiting)
                    {
                        if (s.error.empty() && !s.closing.load())
                        {
                            s.error = "messages came faster than they were read";
                        }
                        s.state.store(static_cast<int>(State::Closed), std::memory_order_release);
                        return;
                    }
                    const u32 length = static_cast<u32>(message.size());
                    const char sizeBytes[4] = { static_cast<char>(length), static_cast<char>(length >> 8), static_cast<char>(length >> 16), static_cast<char>(length >> 24) };
                    s.incoming.append(sizeBytes, 4);
                    s.incoming += message;
                    message.clear();
                }
            }
            if (in.size() == before && out.empty())
            {
                sleepMilliseconds(4);
            }
        }
    }
#endif

    std::string WebSocket::error() const
    {
        if (m_shared == nullptr)
        {
            return "no memory";
        }
        Lock hold(m_shared->lock);
        return m_shared->error;
    }

    bool WebSocket::receive(std::string& out)
    {
        if (m_shared == nullptr)
        {
            return false;
        }
        Lock hold(m_shared->lock);
        std::string& in = m_shared->incoming;
        size_t& at = m_shared->read;
        if (at + 4 > in.size())
        {
            return false;
        }
        const u32 length = static_cast<u32>(static_cast<u8>(in[at])) | static_cast<u32>(static_cast<u8>(in[at + 1])) << 8 |
                           static_cast<u32>(static_cast<u8>(in[at + 2])) << 16 | static_cast<u32>(static_cast<u8>(in[at + 3])) << 24;
        out.assign(in, at + 4, length);
        at += 4 + length;
        // What has been read goes, now and then.
        if (at > 65536 && at * 2 > in.size())
        {
            in.erase(0, at);
            at = 0;
        }
        return true;
    }
}
