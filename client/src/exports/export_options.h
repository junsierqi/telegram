#pragma once
#include <cstdint>
#include <optional>
namespace telegram_like::client::exports {
// Portable account-export selection. Destinations and service authorization are separate.
using Mask=std::uint32_t;
namespace data {
inline constexpr Mask personal_info=0x001,userpics=0x002,contacts=0x004,sessions=0x008,other=0x010,personal_chats=0x020,bot_chats=0x040,private_groups=0x080,public_groups=0x100,private_channels=0x200,public_channels=0x400,stories=0x800,profile_music=0x1000;
inline constexpr Mask all=0x1fff,chats=0x7e0,required_full=personal_chats|bot_chats,never_full=public_groups|public_channels;
inline constexpr Mask defaults=personal_info|userpics|contacts|stories|profile_music|personal_chats|private_groups;
}
namespace media {
inline constexpr Mask photo=0x01,video=0x02,voice=0x04,video_message=0x08,sticker=0x10,gif=0x20,file=0x40,all=0x7f;
}
enum class Format {Html,Json,Both};
inline constexpr std::int64_t mebibyte=1024LL*1024,max_media_size=4000LL*mebibyte;
struct ExportOptions {
 Mask types=data::defaults,full_chats=data::required_full,media_types=media::photo;
 std::int64_t media_size_limit=8*mebibyte;
 Format format=Format::Html;
 bool operator==(const ExportOptions&)const=default;
};
constexpr bool valid_options(const ExportOptions& value){return !(value.types&~data::all)&&!(value.full_chats&~data::all)&&(value.full_chats&data::required_full)==data::required_full&&!(value.full_chats&data::never_full)&&!(value.media_types&~media::all)&&value.media_size_limit>=0&&value.media_size_limit<=max_media_size&&(value.format==Format::Html||value.format==Format::Json||value.format==Format::Both);}
constexpr bool can_start(const ExportOptions& value){return valid_options(value)&&value.types!=0;}
constexpr bool media_visible(const ExportOptions& value){return (value.types&(data::chats|data::profile_music))!=0;}
constexpr std::optional<std::int64_t> size_limit_for_index(int index){
 if(index<0||index>=100)return {};const int n=index+1;const auto mb=n<=10?n:n<=30?10+(n-10)*2:n<=40?50+(n-30)*5:n<=60?100+(n-40)*10:n<=70?300+(n-60)*20:n<=80?500+(n-70)*50:n<=90?1000+(n-80)*100:2000+(n-90)*200;return std::int64_t(mb)*mebibyte;
}
constexpr int nearest_size_index(std::int64_t value){if(value<=0)return 0;if(value>=max_media_size)return 99;int best=0;auto distance=[&](int i){const auto d=*size_limit_for_index(i)-value;return d<0?-d:d;};for(int i=1;i<100;++i)if(distance(i)<distance(best))best=i;return best;}
}
