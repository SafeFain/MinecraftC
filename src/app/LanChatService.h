#pragma once

#include "network/ChatProtocol.h"

#include <deque>

namespace Lan { class Host; class Client; }
class GuestRegistry;
struct LanPlayerRuntime;

class LanChatService {
public:
    // Guest commands and chat share one burst allowance per connection.
    class RateLimit {
    public:
        bool consume(double now);
    private:
        double last = 0;
        float tokens = 5;
    };

    LanChatService(Lan::Host& host, Lan::Client& client, const GuestRegistry& guests)
        : host(host), client(client), guests(guests) {}

    void reset();
    bool send(const std::string& text, double now, const std::string& nickname, bool replica);
    void receiveGuest(LanPlayerRuntime& guest, const Lan::Bytes& payload, double now);
    void receiveHost(const Lan::Bytes& payload);
    void joined(const std::string& nickname);
    void left(const std::string& nickname);
    void commandUnavailable(uint64_t peer);
    std::vector<Lan::ChatMessage> take();

private:
    void enqueue(Lan::ChatMessage message);
    void broadcast(const Lan::ChatMessage& message);

    Lan::Host& host;
    Lan::Client& client;
    const GuestRegistry& guests;
    std::deque<Lan::ChatMessage> inbox;
    RateLimit local;
};
