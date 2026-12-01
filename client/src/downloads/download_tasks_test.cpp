#include "downloads/download_tasks.h"
#include <iostream>
#include <stdexcept>
using namespace telegram_like::client::downloads;
void require(bool value,const char* text){if(!value)throw std::runtime_error(text);}
int main(){try{
 DownloadTasks tasks;const auto original=tasks.begin("actor-one","peer-one","payload","original.txt",10);require(!original.isEmpty()&&tasks.mayCommit(original,"actor-one"),"Original task missing");
 require(!tasks.cancel(original,"actor-two")&&!tasks.finish(original,"actor-two")&&!tasks.task(original,"actor-two")&&tasks.active("actor-two").isEmpty(),"Other owner can inspect or retire task");
 require(tasks.cancel(original,"actor-one")&&!tasks.mayCommit(original,"actor-one")&&tasks.active("actor-one").isEmpty()&&tasks.task(original,"actor-one").has_value(),"Canceled in-flight response can still publish or cancellation tombstone lost");
 const auto retry=tasks.begin("actor-one","peer-one","payload","original.txt",10);require(retry!=original&&tasks.active("actor-one").size()==1,"New request aliases canceled request");require(tasks.finish(original,"actor-one")&&!tasks.mayCommit(original,"actor-one")&&tasks.mayCommit(retry,"actor-one"),"Late canceled response retired replacement");
 const auto other=tasks.begin("actor-two","peer-two","payload","other.txt",11);require(tasks.active("actor-one").size()==1&&tasks.active("actor-two").size()==1,"Owner list leaks tasks");require(!tasks.cancel("0"+retry,"actor-one")&&tasks.mayCommit(retry,"actor-one"),"Noncanonical identity aliases live request");
 require(tasks.finish(retry,"actor-one")&&!tasks.finish(retry,"actor-one")&&!tasks.cancel(retry,"actor-one")&&tasks.mayCommit(other,"actor-two"),"Late duplicate completion affects another request");
 require(tasks.begin({},"peer","payload","file",1).isEmpty()&&tasks.begin("owner","peer",{},"file",1).isEmpty()&&tasks.begin("owner","peer","payload",{},1).isEmpty(),"Invalid task accepted");
 std::cout<<"download tasks owner isolation/cancel publication tombstone/new request identity/late response/noncanonical ID/duplicate completion passed\n";return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
