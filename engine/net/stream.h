#pragma once

#include "base/thread.h"
#include "base/types.h"
#include "net/secure.h"
#include "net/socket.h"

#include <atomic>
#include <stdlib.h>
#include <string.h>
#include <string>

// What HTTP and WebSockets share: reading a web address, and a stream to the machine it names, plain or over TLS.
// These wait, so they are for a thread of their own, never the game's.
namespace nx
{
    // Where a web address points: plain or secure, the machine and its port, and the path asked for (with its query,
    // without any # part).
    struct UrlPlace
    {
        bool secure = false;
        std::string host, path;
        u16 port = 80;
    };

    // An address of the scheme given for plain or for secure ("http://" and "https://", or "ws://" and "wss://").
    // False if it is of neither, holds anything that could end a line early and add one of its own, names a user,
    // or has no machine or a port that can't be.
    inline bool parseUrl(const std::string& url, const char* plain, const char* secure, UrlPlace& out)
    {
        const size_t plainLength = strlen(plain), secureLength = strlen(secure);
        out.secure = url.compare(0, secureLength, secure) == 0;
        if (!out.secure && url.compare(0, plainLength, plain) != 0)
        {
            return false;
        }
        for (const char c : url)
        {
            if (static_cast<u8>(c) <= 32 || c == 127)
            {
                return false;
            }
        }
        const size_t start = out.secure ? secureLength : plainLength;
        const size_t end = url.find_first_of("/?#", start);
        std::string host = url.substr(start, end == std::string::npos ? std::string::npos : end - start);
        if (host.find('@') != std::string::npos)
        {
            return false;
        }
        out.port = out.secure ? 443 : 80;
        const size_t colon = host.find(':');
        if (colon != std::string::npos)
        {
            char* after = nullptr;
            const long port = strtol(host.c_str() + colon + 1, &after, 10);
            if (port < 1 || port > 65535 || after == nullptr || *after != 0)
            {
                return false;
            }
            out.port = static_cast<u16>(port);
            host.resize(colon);
        }
        if (host.empty() || host.size() > 200)
        {
            return false;
        }
        out.host = host;
        out.path = end == std::string::npos ? "/" : url.substr(end, url.find('#', end) - end);
        if (out.path.empty() || out.path[0] != '/')
        {
            out.path = "/" + out.path;
        }
        return true;
    }

#if defined(__EMSCRIPTEN__)
    // In a browser, which asks for itself: 0 if the page may reach url, 1 if it isn't an address of either scheme (or
    // not one the browser can read), 2 if it is plain and the page secure, which the browser refuses but for this
    // machine's own.
    int webReach(const std::string& url, const char* plain, const char* secure);
#endif

    // Connected to the place, and greeted over TLS if it is secure. Gives up after patience seconds of nothing
    // happening, or once stop is set (looking the name up can't be called off: that waits as long as the system's
    // lookup does). On failure, why says why.
    inline bool openStream(const UrlPlace& place, TcpSocket& socket, SecureStream& tls, const std::atomic<bool>& stop, double patience, const char*& why)
    {
        u32 ip = 0;
        if (stop.load())
        {
            why = "called off";
            return false;
        }
        if (!netResolve(place.host.c_str(), ip))
        {
            why = "there is nothing of that name";
            return false;
        }
        if (stop.load() || !socket.connect({ ip, place.port }))
        {
            why = "it could not be reached";
            return false;
        }
        for (double waited = 0; socket.update() == TcpState::Connecting; waited += 0.004)
        {
            if (waited > patience || stop.load())
            {
                why = "it took too long";
                return false;
            }
            sleepMilliseconds(4);
        }
        if (socket.state() != TcpState::Open)
        {
            why = "it could not be reached";
            return false;
        }
        if (place.secure && !tls.start(socket, place.host.c_str(), stop, patience))
        {
            why = tls.error();
            return false;
        }
        return true;
    }

    // All of it sent, over TLS if secure, waiting while the socket is full. False if it closes, nothing goes for
    // patience seconds, or stop is set.
    inline bool sendAll(TcpSocket& socket, SecureStream& tls, bool secure, const void* data, size_t size, const std::atomic<bool>& stop, double patience)
    {
        if (secure)
        {
            return tls.send(data, size);
        }
        const char* bytes = static_cast<const char*>(data);
        size_t at = 0;
        for (double waited = 0; at < size;)
        {
            const size_t sent = socket.send(bytes + at, size - at);
            at += sent;
            if (sent == 0)
            {
                if (socket.state() != TcpState::Open || waited > patience || stop.load())
                {
                    return false;
                }
                sleepMilliseconds(4);
                waited += 0.004;
            }
        }
        return true;
    }
}
