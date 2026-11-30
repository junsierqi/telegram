#include "exports/export_options.h"
#include <iostream>
#include <stdexcept>
using namespace telegram_like::client::exports;
void require(bool condition,const char* text){if(!condition)throw std::runtime_error(text);}
int main(){try{
 ExportOptions value;require(valid_options(value)&&can_start(value)&&value.types==0x18a7&&value.full_chats==0x60&&value.media_types==1&&value.media_size_limit==8*mebibyte,"Pinned default selection changed");
 value.types=data::stories;require(!media_visible(value)&&can_start(value),"Stories-only invented chat media options");value.types|=data::profile_music;require(media_visible(value),"Profile music did not expose media options");value.types=0;require(valid_options(value)&&!can_start(value)&&!media_visible(value),"No selection is not a retained non-startable draft");
 value={};value.types|=0x2000;require(!valid_options(value),"Unknown data bits accepted");value={};value.media_types|=0x80;require(!valid_options(value),"Unknown media bits accepted");value={};value.full_chats|=data::public_groups;require(!valid_options(value),"Public groups can export more than own messages");value={};value.full_chats&=~data::bot_chats;require(!valid_options(value),"Mandatory full personal/bot invariant lost");
 value={};for(auto format:{Format::Html,Format::Json,Format::Both}){value.format=format;require(valid_options(value),"UI format choice dropped");}value.format=static_cast<Format>(99);require(!valid_options(value),"Unknown format accepted");value={};value.media_size_limit=max_media_size+1;require(!valid_options(value),"Size overflow accepted");value.media_size_limit=-1;require(!valid_options(value),"Negative size accepted");
 require(!size_limit_for_index(-1)&&!size_limit_for_index(100),"Out-of-range size index accepted");std::int64_t previous=0;for(int i=0;i<100;++i){const auto size=*size_limit_for_index(i);require(size>previous&&size<=max_media_size&&nearest_size_index(size)==i,"Size values not monotonic/round-trippable");previous=size;}
 require(*size_limit_for_index(0)==mebibyte&&*size_limit_for_index(7)==8*mebibyte&&*size_limit_for_index(9)==10*mebibyte&&*size_limit_for_index(10)==12*mebibyte&&*size_limit_for_index(29)==50*mebibyte&&*size_limit_for_index(39)==100*mebibyte&&*size_limit_for_index(59)==300*mebibyte&&*size_limit_for_index(69)==500*mebibyte&&*size_limit_for_index(79)==1000*mebibyte&&*size_limit_for_index(89)==2000*mebibyte&&previous==4000*mebibyte,"Pinned non-linear size boundaries changed");
 std::cout<<"export options source defaults/empty draft/public-full-mask/media-profile visibility/three formats/100 sizes/invalid bounds passed\n";return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
