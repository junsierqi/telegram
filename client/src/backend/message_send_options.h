#pragma once
#include <string>

namespace telegram_like::client::backend {
// Portable send intent. The provider authorizes peer/reply/media and time;
// these values neither grant permissions nor assert delivery.
struct MessageSendOptions {
    std::string reply_to_message_id;
    bool silent=false;
    long long scheduled_at_ms=0;
    [[nodiscard]] bool is_default()const noexcept{return reply_to_message_id.empty()&&!silent&&scheduled_at_ms==0;}
    bool operator==(const MessageSendOptions&)const=default;
};
[[nodiscard]] inline bool valid_message_send_options(const MessageSendOptions& value)noexcept{
    return value.scheduled_at_ms>=0;
}
} // namespace telegram_like::client::backend
