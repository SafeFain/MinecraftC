#include "app/LanChatService.h"

#include "app/GuestRegistry.h"
#include "network/Session.h"

#include <algorithm>
#include <iterator>
#include <utility>

bool LanChatService::RateLimit::consume(double now) {
    tokens = std::min(5.f, tokens + static_cast<float>(std::max(0., now - last)));
    last = now;
    if (tokens < 1) return false;
    tokens -= 1;
    return true;
}

void LanChatService::reset() {
    inbox.clear();
    local = {};
}

bool LanChatService::send(const std::string& text, double now, const std::string& nickname, bool replica) {
    auto budget = local;
    if (!budget.consume(now)) return false;
    try {
        Lan::ChatMessage message{Lan::ChatKind::Message, {}, text};
        if (replica) {
            if (!client.send({Lan::MessageType::Chat, 0, Lan::encodeChat(message)})) return false;
        } else {
            message.nickname = nickname;
            broadcast(message);
        }
        local = budget;
        return true;
    } catch (const Lan::ProtocolError&) {
        return false;
    }
}

void LanChatService::receiveGuest(LanPlayerRuntime& guest, const Lan::Bytes& payload, double now) {
    auto message = Lan::decodeChat(payload);
    if (message.kind != Lan::ChatKind::Message || !message.nickname.empty())
        throw Lan::ProtocolError("Invalid guest chat sender");
    if (!guest.chatLimit.consume(now)) return;
    message.nickname = guest.profile.identity.nickname;
    broadcast(message);
}

void LanChatService::receiveHost(const Lan::Bytes& payload) {
    enqueue(Lan::decodeChat(payload));
}

void LanChatService::joined(const std::string& nickname) {
    broadcast({Lan::ChatKind::Joined, nickname, {}});
}

void LanChatService::left(const std::string& nickname) {
    broadcast({Lan::ChatKind::Left, nickname, {}});
}

void LanChatService::commandUnavailable(uint64_t peer) {
    const Lan::ChatMessage message{Lan::ChatKind::Message, "", "Plugin command unavailable or restricted to the host"};
    (void)host.send(peer, {Lan::MessageType::Chat, 0, Lan::encodeChat(message)});
}

void LanChatService::enqueue(Lan::ChatMessage message) {
    inbox.push_back(std::move(message));
    if (inbox.size() > 100) inbox.pop_front();
}

void LanChatService::broadcast(const Lan::ChatMessage& message) {
    const auto payload = Lan::encodeChat(message);
    enqueue(message);
    for (auto [id, guest] : guests.ordered())
        (void)host.send(id, {Lan::MessageType::Chat, 0, payload});
}

std::vector<Lan::ChatMessage> LanChatService::take() {
    std::vector<Lan::ChatMessage> messages(std::make_move_iterator(inbox.begin()),
                                           std::make_move_iterator(inbox.end()));
    inbox.clear();
    return messages;
}
