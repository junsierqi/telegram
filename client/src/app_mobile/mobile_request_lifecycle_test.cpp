#include "app_mobile/mobile_chat_bridge.h"
#include "async/qt_request_context.h"
#include <QCoreApplication>
#include <QTimer>
#include <QVariantMap>
#include <chrono>
#include <future>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <thread>

using telegram_like::client::async::QtRequestContext;
struct MobileChatBridgeTestAccess {
    static auto token(const MobileChatBridge& bridge) { return bridge.requests_.capture(); }
};
namespace {
void require(bool value,const char* message) { if(!value)throw std::runtime_error(message); }
void context_tests() {
    QObject receiver;
    QtRequestContext context(&receiver);
    int called=0;
    const auto old=context.capture();
    require(QtRequestContext::post(old,[&]{++called;}),"Initial post failed");
    context.next_generation();
    QCoreApplication::sendPostedEvents();
    require(called==0,"Queued old generation executed");
    const auto current=context.capture();
    require(QtRequestContext::post(current,[&]{++called;}),"Current post failed");
    QCoreApplication::sendPostedEvents();
    require(called==1,"Current generation did not execute");
    std::promise<void> reached,release;
    auto future=release.get_future().share();
    std::atomic<bool> rejected=false;
    context.run([&,current,future]{reached.set_value();future.wait();rejected=!QtRequestContext::post(current,[&]{++called;});});
    require(reached.get_future().wait_for(std::chrono::seconds(5))==std::future_status::ready,"Owned worker did not start");
    context.invalidate();
    release.set_value();
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
    while(current.pending()&&std::chrono::steady_clock::now()<deadline)std::this_thread::yield();
    require(current.pending()==0&&rejected,"Worker accessed invalid receiver");
    QCoreApplication::sendPostedEvents();
    require(called==1,"Invalid receiver callback executed");
    auto owner=std::make_unique<QObject>();
    QtRequestContext destroyed(owner.get());
    auto token=destroyed.capture();
    require(QtRequestContext::post(token,[&]{++called;}),"Pre-destruction enqueue failed");
    destroyed.invalidate();owner.reset();
    require(!QtRequestContext::post(token,[&]{++called;}),"Destroyed owner accepted enqueue");
    QCoreApplication::sendPostedEvents();
    require(called==1,"Destroyed owner's queued callback executed");
}
} // namespace

int main(int argc,char** argv) {
    QCoreApplication app(argc,argv);
    try {
        require(argc==3,"Usage: mobile_request_lifecycle_test port mode");
        context_tests();
        const auto port=QString::fromLatin1(argv[1]).toInt();
        const auto mode=std::string(argv[2]);
        auto bridge=std::make_unique<MobileChatBridge>();
        const auto token=MobileChatBridgeTestAccess::token(*bridge);
        unsigned identities=0,profiles=0,errors=0;
        QString last_identity;
        bool unexpected=false,finished=false;
        QObject::connect(bridge.get(),&MobileChatBridge::identityChanged,&app,[&]{
            if(!bridge){unexpected=true;return;}
            const auto user=bridge->currentUserId();
            if(user.isEmpty()||user==last_identity)return;
            last_identity=user;
            ++identities;std::cout<<"identity "<<user.toStdString()<<std::endl;
        });
        QObject::connect(bridge.get(),&MobileChatBridge::profileReady,&app,[&](const QVariantMap& profile){
            ++profiles;
            if(!bridge||profile.value("userId").toString()!=bridge->currentUserId())unexpected=true;
            std::cout<<"profile "<<profile.value("userId").toString().toStdString()<<std::endl;
        });
        QObject::connect(bridge.get(),&MobileChatBridge::errorReported,&app,[&](const QString&){++errors;});
        QTimer poll;
        poll.setInterval(1);
        QObject::connect(&poll,&QTimer::timeout,&app,[&]{
            if(token.pending())return;
            poll.stop();
            // All worker posts precede pending==0; a queued barrier drains them.
            QTimer::singleShot(0,&app,[&]{
                if(mode=="destroy-login")unexpected|=bridge!=nullptr||identities!=0;
                else if(mode=="destroy-profile")unexpected|=bridge!=nullptr||identities!=1||profiles!=0;
                else unexpected|=!bridge||bridge->currentUserId()!="u_bob"||
                    (mode=="profile"?(profiles!=1||identities!=2):(identities!=1));
                unexpected|=errors!=0;
                finished=true;
                std::cout<<(unexpected?"failed":"complete")<<std::endl;
                app.quit();
            });
        });
        std::thread commands([&]{
            std::string line;
            while(std::getline(std::cin,line)) {
                if (!line.empty() && line.back() == '\r') {
                    line.pop_back();
                }
                QMetaObject::invokeMethod(&app,[&,line]{
                    if(line=="alice"||line=="bob") {
                        const auto user=QString::fromStdString(line);
                        bridge->connectAndLogin("127.0.0.1",port,user,user+"_pw","lifecycle-"+user);
                    } else if(line=="profile")bridge->refreshProfile();
                    else if(line=="destroy") {bridge.reset();std::cout<<"destroyed"<<std::endl;}
                    else if(line=="finish")poll.start();
                    else { std::cout << "unexpected fixture command" << std::endl; }
                },Qt::QueuedConnection);
            }
        });
        QTimer::singleShot(20000,&app,&QCoreApplication::quit);
        std::cout << "ready" << std::endl;
        app.exec();commands.join();
        return finished&&!unexpected?0:1;
    } catch(const std::exception& error) {
        std::cerr<<"mobile lifecycle failed: "<<error.what()<<'\n';return 1;
    }
}
