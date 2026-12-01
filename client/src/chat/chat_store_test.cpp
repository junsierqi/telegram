#include "chat/chat_store.h"

#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <type_traits>

namespace chat=telegram_like::client::chat;
namespace backend=telegram_like::client::backend;
namespace {
void require(bool condition,const char* message){if(!condition)throw std::runtime_error(message);}
backend::SyncResult fixture(){
    backend::SyncResult result;result.ok=true;
    backend::SyncedConversation conversation;conversation.conversation_id="room";conversation.title="Shared room";conversation.peer_kind="group";conversation.participant_user_ids={"alice","blake","charlie"};
    backend::SyncedMessage first;first.message_id="opaque_z";first.sender_user_id="alice";first.text="first needle";first.created_at_ms=1700000000000;
    auto second=first;second.message_id="opaque_a";second.sender_user_id="blake";second.text="incoming";second.attachment_id="attachment";second.filename="image.png";second.mime_type="image/png";
    auto third=first;third.message_id="opaque_x";third.text="third needle";third.created_at_ms+=2000;
    conversation.messages={first,second,third};conversation.read_markers={{"blake","opaque_z"},{"charlie","unknown_later_looking_id"},{"blake","opaque_z"}};result.conversations.push_back(conversation);return result;
}
}
int main(int argc,char** argv){
    try{
        require(argc==2,"Expected isolated cache path");
        {
            chat::ChatStore unread_store;
            unread_store.set_current_user("alice");
            unread_store.set_selected_read_active(false);
            auto snapshot = fixture();
            snapshot.conversations.front().unread_count = 57;
            unread_store.apply_sync(snapshot);
            require(unread_store.conversation_view().front().unread_count == 57,
                    "Full sync lost the authoritative unread total outside the loaded page");
            snapshot.full_snapshot = false;
            snapshot.conversations.front().messages.clear();
            snapshot.conversations.front().unread_count = 3;
            unread_store.apply_incremental_sync(snapshot);
            require(unread_store.conversation_view().front().unread_count == 3,
                    "Incremental sync lost the authoritative unread total");
            snapshot.conversations.front().unread_count.reset();
            unread_store.apply_incremental_sync(snapshot);
            require(unread_store.conversation_view().front().unread_count == 3,
                    "A legacy snapshot cleared an existing unread total");
        }

        static_assert(std::is_same_v<decltype(chat::Conversation{}.messages),std::vector<chat::Message>>);
        chat::ChatStore store;store.set_account_scope("scope-a");store.set_current_user("alice");store.set_selected_read_active(false);const auto initial=fixture();store.apply_sync(initial);store.set_selected_conversation("room");
        require(store.delivery_state("missing","opaque_z").state==chat::DeliveryState::Unknown&&store.delivery_tick("room","missing").empty(),"Unknown identity became a delivery claim");
        const auto first=store.delivery_state("room","opaque_z");require(first.state==chat::DeliveryState::Read&&first.readers==std::vector<std::string>{"blake"}&&store.delivery_tick("room","opaque_z")=="read","Read facts were duplicated or inferred from opaque marker text");
        require(store.delivery_state("room","opaque_x").state==chat::DeliveryState::Sent&&store.delivery_tick("room","opaque_x")=="sent","Unknown read marker fabricated progress");
        require(store.delivery_state("room","opaque_a").state==chat::DeliveryState::Received&&store.delivery_state("room","opaque_a").readers.empty(),"Incoming message exposed outgoing delivery facts");
        require(store.search_selected_messages("needle").size()==2,"Common message search behavior changed");
        const auto pending=store.add_pending_message("room","pending needle",1700000004000,"opaque_a");require(store.delivery_state("room",pending).state==chat::DeliveryState::Pending&&store.delivery_tick("room",pending)=="pending","Pending state not common");
        store.fail_pending_message("room",pending,"fixture rejected");require(store.delivery_state("room",pending).state==chat::DeliveryState::Failed&&store.delivery_tick("room",pending)=="failed","Failed state not common");
        backend::MessageResult accepted;accepted.ok=true;accepted.message_id="ack_opaque";accepted.text="accepted needle";accepted.sender_user_id="alice";accepted.created_at_ms=1700000005000;store.resolve_pending_message("room",pending,accepted);require(store.delivery_state("room",pending).state==chat::DeliveryState::Unknown&&store.delivery_state("room","ack_opaque").state==chat::DeliveryState::Sent,"ACK did not replace pending identity");
        const auto read=[](const char* user){return std::string("{\"type\":\"message_read_update\",\"payload\":{\"conversation_id\":\"room\",\"reader_user_id\":\"")+user+"\",\"last_read_message_id\":\"ack_opaque\"}}";};
        {
            auto scheduled_store = store;
            const auto scheduled_pending = scheduled_store.add_pending_attachment_message(
                "room", "Future attachment", "future.bin", "application/octet-stream", 7,
                1700000006000, std::nullopt, {"opaque_a", true, 1700000010000});
            auto queued = accepted;
            queued.message_id = "scheduled_attachment";
            queued.scheduled = true;
            queued.scheduled_at_ms = 1700000010000;
            scheduled_store.resolve_pending_message("room", scheduled_pending, queued);
            require(scheduled_store.delivery_state("room", scheduled_pending).state == chat::DeliveryState::Unknown,
                    "Scheduled ACK left a pending attachment");
            require(scheduled_store.selected_conversation()->last_message_id == "ack_opaque",
                    "Scheduled ACK changed the last delivered message");
        }
        store.apply_push("message_read_update",read("charlie"));store.apply_push("message_read_update",read("blake"));require(store.delivery_state("room","ack_opaque").readers==std::vector<std::string>({"blake","charlie"}),"Canonical read recipients changed ordering or actor isolation");
        // Replay stale content without replacing independent authoritative read
        // markers. Deleted metadata remains internal, excluded from searches.
        store.apply_message_deleted("room","opaque_a");auto contentOnly=initial;contentOnly.conversations[0].read_markers.clear();store.apply_incremental_sync(contentOnly);const auto* conversation=store.selected_conversation();require(conversation,"Shared selected conversation disappeared");const auto deleted=std::find_if(conversation->messages.begin(),conversation->messages.end(),[](const auto& message){return message.message_id=="opaque_a";});require(deleted!=conversation->messages.end()&&deleted->deleted&&deleted->text.empty()&&store.search_selected_messages("image.png").empty()&&store.filtered_conversations("image/png").empty(),"Stale content resurrected a tombstone or exposed deleted attachment metadata");
        backend::PollActionResult poll;
        poll.ok = poll.created = true;
        poll.conversation_id = "room";
        poll.message_id = "poll-message";
        poll.sender_user_id = "blake";
        poll.question = "Preferred day?";
        poll.created_at_ms = 1700000006000;
        poll.poll.emplace();
        poll.poll->revision = 2;
        poll.poll->options = {{"Monday", 0}, {"Friday", 1}};
        poll.poll->my_choices = std::vector<int>{1};
        poll.poll->public_votes = true;
        poll.poll->open_answers = true;
        poll.poll->shuffle_options = true;
        poll.poll->option_order = {1, 0};
        store.apply_poll_update(poll);
        store.apply_push("poll_updated", R"({"payload":{"conversation_id":"room","message_id":"poll-message","poll":{"revision":3,"options":[{"text":"Monday","vote_count":1},{"text":"Friday","vote_count":1}],"total_voters":2,"public_votes":true,"open_answers":true,"shuffle_options":true}}})");
        poll.created = false;
        store.apply_poll_update(poll);
        store.apply_push("conversation_updated", R"({"payload":{"conversation_id":"room","group_policy":{"allowed":8192}}})");
        backend::MessageResult checklist;
        checklist.ok = true;
        checklist.message_id = "checklist-message";
        checklist.text = "Release checklist";
        checklist.sender_user_id = "alice";
        checklist.created_at_ms = 1700000007000;
        checklist.checklist = backend::ChecklistSnapshot{{{1, "Run tests", {}, 0}}, true, true, 1};
        store.apply_sent_message("room", checklist);
        store.apply_push("checklist_updated", R"({"payload":{"conversation_id":"room","message_id":"checklist-message","checklist":{"revision":2,"allow_add":true,"allow_mark":true,"tasks":[{"task_id":1,"text":"Run tests","done_by":"blake","done_at_ms":1700000008000}]}}})");
        store.apply_checklist_update("room", checklist);
        store.apply_push("message_deliver", R"({"payload":{"conversation_id":"room","message_id":"story-reply","sender_user_id":"blake","text":"Reply","story_reply_to_id":"original-story"}})");
        store.apply_push("message_deliver", R"({"payload":{"conversation_id":"room","message_id":"private-attribution","sender_user_id":"blake","text":"Forwarded text","forwarded_from_name":"Original Name"}})");
        store.apply_push("conversation_updated", R"({"payload":{"conversation_id":"room","group_member_tag_revision":2,"group_member_tags":{"blake":"Reviewer"}}})");
        store.apply_push("conversation_updated", R"({"payload":{"conversation_id":"room","group_member_tag_revision":1,"group_member_tags":{"blake":"Old tag"}}})");
        std::string error;require(store.save_to_file(argv[1],&error),"Shared cache save failed");chat::ChatStore loaded;loaded.set_account_scope("scope-a");loaded.set_current_user("alice");require(loaded.load_from_file(argv[1],&error)&&loaded.selected_conversation_id()=="room"&&loaded.delivery_state("room","ack_opaque").readers==std::vector<std::string>({"blake","charlie"}),"Shared cache lost identity/read facts");
        const auto& messages = loaded.selected_conversation()->messages;
        require(loaded.selected_conversation()->group_permissions == backend::GroupPolicy::kChangeInfo,
            "The shared cache lost the group permission updated by the service");
        const auto saved_poll = std::find_if(messages.begin(), messages.end(), [&](const auto& message) { return message.message_id == poll.message_id; });
        require(saved_poll != messages.end() && saved_poll->poll && saved_poll->poll->revision == 3
            && saved_poll->poll->total_voters == 2 && saved_poll->poll->public_votes && saved_poll->poll->open_answers
            && saved_poll->poll->shuffle_options && saved_poll->poll->option_order == std::vector<int>({1, 0})
            && saved_poll->poll->my_choices == std::vector<int>{1},
            "Cached poll lost newer tallies or the current account's choices");
        const auto saved_checklist = std::find_if(messages.begin(), messages.end(), [&](const auto& message) { return message.message_id == checklist.message_id; });
        require(saved_checklist != messages.end() && saved_checklist->checklist && saved_checklist->checklist->revision == 2
            && saved_checklist->checklist->tasks.front().done_by == "blake", "Cached checklist lost a newer task completion");
        const auto story_reply = std::find_if(messages.begin(), messages.end(),
            [](const auto& message) { return message.message_id == "story-reply"; });
        require(story_reply != messages.end() && story_reply->story_reply_to_id == "original-story",
            "The shared message cache lost the story reference");
        const auto forwarded = std::find_if(messages.begin(), messages.end(),
            [](const auto& message) { return message.message_id == "private-attribution"; });
        require(forwarded != messages.end() && forwarded->forwarded_from_name == "Original Name"
            && forwarded->forwarded_from_sender_user_id.empty() && forwarded->forwarded_from_message_id.empty()
            && forwarded->forwarded_from_conversation_id.empty(),
            "The shared message cache lost the forward label or displayed a private source identifier");
        require(loaded.selected_conversation()->group_member_tags.revision == 2
            && loaded.selected_conversation()->group_member_tags.tags.at("blake") == "Reviewer",
            "The shared cache lost the current group tags or accepted a stale push");
        chat::ChatStore other;other.set_account_scope("scope-b");other.set_current_user("bob");require(!other.load_from_file(argv[1],&error)&&other.conversation_view().empty(),"Another account loaded shared cached data");
        loaded.set_current_user("bob");require(loaded.conversation_view().empty()&&loaded.selected_conversation_id().empty()&&loaded.delivery_tick("room","ack_opaque").empty(),"Actor change retained prior account state");loaded.set_account_scope("scope-c");require(loaded.current_user_id().empty()&&loaded.account_scope()=="scope-c","Scope change failed to clear actor state");
        std::cout<<"[ok] shared Qt-free chat store canonical delivery/readers/opaque IDs/pending-failure-ACK/search/tombstones/cache/actor-scope isolation\n";
        return 0;
    }catch(const std::exception& error){std::cerr<<"[FAIL] "<<error.what()<<'\n';return 1;}
}
