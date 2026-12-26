// The page in the browser and the WebSocket it takes the pictures from. 127.0.0.1 only.
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <winsock2.h>
#include <windows.h>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class Server {
public:
    std::function<void(const uint8_t *, size_t)> onMessage;
    std::function<void(const std::string &)> log;
    std::function<void(bool)> onClient;

    bool start(int port, const std::string &pageFile) {
        port_ = port; page_ = pageFile;
        WSADATA w; if (WSAStartup(MAKEWORD(2, 2), &w)) return false;
        listen_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        BOOL one = 1; setsockopt(listen_, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (char *)&one, sizeof one);
        sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons((u_short)port); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (bind(listen_, (sockaddr *)&a, sizeof a) || listen(listen_, 8)) { closesocket(listen_); listen_ = INVALID_SOCKET; WSACleanup(); return false; }
        run_ = true;
        thread_ = std::thread([this] { acceptLoop(); });
        return true;
    }
    void stop() {
        if (!run_.exchange(false)) return;
        closesocket(listen_);
        { std::lock_guard<std::mutex> l(m_); if (client_ != INVALID_SOCKET) shutdown(client_, SD_BOTH); }
        if (thread_.joinable()) thread_.join();
        for (int i = 0; i < 300 && live_ > 0; i++) Sleep(10);
        WSACleanup();
    }
    bool connected() { std::lock_guard<std::mutex> l(m_); return client_ != INVALID_SOCKET; }

    // One binary message of two parts; false if nobody listens. Blocks while the socket is full.
    bool send(const void *head, size_t nh, const void *body, size_t nb, int opcode = 2) {
        std::lock_guard<std::mutex> w(write_);
        SOCKET s; { std::lock_guard<std::mutex> l(m_); s = client_; }
        if (s == INVALID_SOCKET) return false;
        uint8_t h[10]; size_t n = nh + nb, k = 2;
        h[0] = (uint8_t)(0x80 | opcode);
        if (n < 126) h[1] = (uint8_t)n;
        else if (n < 65536) { h[1] = 126; h[2] = (uint8_t)(n >> 8); h[3] = (uint8_t)n; k = 4; }
        else { h[1] = 127; for (int i = 0; i < 8; i++) h[2 + i] = (uint8_t)((uint64_t)n >> (56 - 8 * i)); k = 10; }
        return all(s, h, k) && all(s, head, nh) && all(s, body, nb);
    }
    bool text(const std::string &t) { return send(t.data(), t.size(), "", 0, 1); }

private:
    int port_ = 0; std::string page_;
    SOCKET listen_ = INVALID_SOCKET, client_ = INVALID_SOCKET;
    std::atomic<bool> run_{false}; std::atomic<int> live_{0};
    std::thread thread_; std::mutex m_, write_;

    static bool all(SOCKET s, const void *p, size_t n) {
        const char *c = (const char *)p;
        while (n) { int r = ::send(s, c, (int)(n > (1u << 20) ? (1u << 20) : n), 0); if (r <= 0) return false; c += r; n -= (size_t)r; }
        return true;
    }
    static bool recvAll(SOCKET s, void *p, size_t n) {
        char *c = (char *)p;
        while (n) { int r = recv(s, c, (int)n, 0); if (r <= 0) return false; c += r; n -= (size_t)r; }
        return true;
    }
    void acceptLoop() {
        while (run_) {
            SOCKET s = accept(listen_, nullptr, nullptr);
            if (s == INVALID_SOCKET) { if (run_) Sleep(50); continue; }
            live_++;
            std::thread([this, s] { serve(s); closesocket(s); live_--; }).detach();
        }
    }
    static std::string header(const std::string &q, const char *name) {
        std::string low = q, key = std::string("\r\n") + name + ":";
        for (auto &c : low) c = (char)tolower((unsigned char)c);
        size_t i = low.find(key); if (i == std::string::npos) return "";
        i += key.size(); while (i < q.size() && q[i] == ' ') i++;
        return q.substr(i, q.find("\r\n", i) - i);
    }
    void reply(SOCKET s, const char *status, const std::string &type, const std::string &body) {
        std::string h = std::string("HTTP/1.1 ") + status + "\r\nContent-Type: " + type + "\r\nContent-Length: " + std::to_string(body.size()) +
            "\r\nCache-Control: no-store\r\nX-Frame-Options: DENY\r\nConnection: close\r\n\r\n";
        all(s, h.data(), h.size()); all(s, body.data(), body.size());
        shutdown(s, SD_SEND);
    }
    void serve(SOCKET s) {
        DWORD ms = 5000; setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (char *)&ms, sizeof ms);
        std::string q; char b[2048];
        while (q.find("\r\n\r\n") == std::string::npos) {
            int r = recv(s, b, sizeof b, 0); if (r <= 0 || q.size() > 16384) return;
            q.append(b, (size_t)r);
        }
        // only this address: no other site may read the pictures, and no name rebound to 127.0.0.1
        std::string self = "127.0.0.1:" + std::to_string(port_);
        if (header(q, "host") != self) return reply(s, "403 Forbidden", "text/plain", "wrong host");
        std::string path = q.substr(0, q.find("\r\n"));
        if (path.rfind("GET ", 0) != 0) return reply(s, "405 Method Not Allowed", "text/plain", "");
        path = path.substr(4, path.find(' ', 4) - 4);
        if (path == "/stream") {
            if (header(q, "origin") != "http://" + self) return reply(s, "403 Forbidden", "text/plain", "wrong origin");
            return webSocket(s, header(q, "sec-websocket-key"));
        }
        if (path != "/" && path.rfind("/?", 0) != 0) return reply(s, "404 Not Found", "text/plain", "");
        std::string body; if (FILE *f = fopen(page_.c_str(), "rb")) { size_t n; while ((n = fread(b, 1, sizeof b, f)) > 0) body.append(b, n); fclose(f); }
        if (body.empty()) return reply(s, "500 Internal Server Error", "text/plain", "page file missing");
        reply(s, "200 OK", "text/html; charset=utf-8", body);
    }
    void webSocket(SOCKET s, const std::string &key) {
        if (key.empty() || key.size() > 64) return;
        std::string h = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: " +
            base64(sha1(key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11")) + "\r\n\r\n";
        BOOL one = 1; setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (char *)&one, sizeof one);
        int buf = 6 << 20; setsockopt(s, SOL_SOCKET, SO_SNDBUF, (char *)&buf, sizeof buf);
        DWORD never = 0; setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (char *)&never, sizeof never);
        if (!all(s, h.data(), h.size())) return;
        {   // the newest page wins; the old one's read ends
            std::lock_guard<std::mutex> l(m_);
            if (client_ != INVALID_SOCKET) shutdown(client_, SD_BOTH);
            client_ = s;
        }
        if (onClient) onClient(true);
        std::vector<uint8_t> msg;
        for (;;) {
            uint8_t f[2]; if (!recvAll(s, f, 2)) break;
            uint64_t n = f[1] & 127; uint8_t x[8], mask[4];
            if (n == 126) { if (!recvAll(s, x, 2)) break; n = (uint64_t)x[0] << 8 | x[1]; }
            else if (n == 127) break;                              // the page sends nothing that long
            if (!(f[1] & 128) || !(f[0] & 128) || !recvAll(s, mask, 4)) break;
            msg.resize((size_t)n); if (n && !recvAll(s, msg.data(), (size_t)n)) break;
            for (size_t i = 0; i < n; i++) msg[i] ^= mask[i & 3];
            int op = f[0] & 15;
            if (op == 8) break;
            if (op == 9) { send(msg.data(), msg.size(), "", 0, 10); continue; }
            if (op == 2 && onMessage) onMessage(msg.data(), msg.size());
        }
        bool mine;
        {
            std::lock_guard<std::mutex> l(m_);
            mine = client_ == s; if (mine) client_ = INVALID_SOCKET;
        }
        shutdown(s, SD_BOTH);
        std::lock_guard<std::mutex> w(write_);                     // no send is still using the socket
        if (mine && onClient) onClient(false);
    }
    static std::string sha1(const std::string &in) {
        uint32_t h[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
        std::string m = in; m += (char)0x80; while (m.size() % 64 != 56) m += (char)0;
        uint64_t bits = (uint64_t)in.size() * 8; for (int i = 7; i >= 0; i--) m += (char)(bits >> (8 * i));
        auto rol = [](uint32_t v, int n) { return v << n | v >> (32 - n); };
        for (size_t o = 0; o < m.size(); o += 64) {
            uint32_t w[80];
            for (int i = 0; i < 16; i++) w[i] = (uint32_t)(uint8_t)m[o + i * 4] << 24 | (uint32_t)(uint8_t)m[o + i * 4 + 1] << 16 | (uint32_t)(uint8_t)m[o + i * 4 + 2] << 8 | (uint8_t)m[o + i * 4 + 3];
            for (int i = 16; i < 80; i++) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
            uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
            for (int i = 0; i < 80; i++) {
                uint32_t f, k;
                if (i < 20) { f = (b & c) | (~b & d); k = 0x5A827999; } else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1; }
                else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDC; } else { f = b ^ c ^ d; k = 0xCA62C1D6; }
                uint32_t t = rol(a, 5) + f + e + k + w[i]; e = d; d = c; c = rol(b, 30); b = a; a = t;
            }
            h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
        }
        std::string r; for (uint32_t v : h) for (int i = 3; i >= 0; i--) r += (char)(v >> (8 * i));
        return r;
    }
    static std::string base64(const std::string &in) {
        static const char t[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        std::string r;
        for (size_t i = 0; i < in.size(); i += 3) {
            uint32_t v = (uint32_t)(uint8_t)in[i] << 16 | (i + 1 < in.size() ? (uint32_t)(uint8_t)in[i + 1] << 8 : 0) | (i + 2 < in.size() ? (uint8_t)in[i + 2] : 0);
            r += t[v >> 18]; r += t[v >> 12 & 63]; r += i + 1 < in.size() ? t[v >> 6 & 63] : '='; r += i + 2 < in.size() ? t[v & 63] : '=';
        }
        return r;
    }
};
