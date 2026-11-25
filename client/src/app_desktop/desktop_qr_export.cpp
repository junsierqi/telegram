#include "app_desktop/desktop_qr_export.h"

#include <QCoreApplication>
#include <QThread>

namespace telegram_like::client::app_desktop {

NativeQrExportQueue::NativeQrExportQueue(QObject* parent)
:QObject(parent),state_(std::make_shared<State>()){
    setObjectName("peerQrExportQueue");pool_.setMaxThreadCount(1);
    if(auto* app=QCoreApplication::instance())QObject::connect(app,&QCoreApplication::aboutToQuit,this,[this]{stop();});
}
NativeQrExportQueue::~NativeQrExportQueue(){stop();}
bool NativeQrExportQueue::accepting()const{return !state_->stopping.load(std::memory_order_acquire);}
int NativeQrExportQueue::activeCount()const{return pool_.activeThreadCount();}
bool NativeQrExportQueue::submit(std::function<QImage()> compose,std::function<void(QImage)> completed){
    Q_ASSERT(QThread::currentThread()==thread());
    if(!accepting()||!compose||!completed)return false;
    pool_.start([this,state=state_,compose=std::move(compose),completed=std::move(completed)]()mutable{
        if(state->stopping.load(std::memory_order_acquire))return;
        auto image=compose();
        if(state->stopping.load(std::memory_order_acquire))return;
        // This receiver stays alive until stop() has joined every active job.
        // All caller/widget guards are evaluated by the completion on its GUI thread.
        QMetaObject::invokeMethod(this,[state,image=std::move(image),completed=std::move(completed)]()mutable{
            if(!state->stopping.load(std::memory_order_acquire))completed(std::move(image));
        },Qt::QueuedConnection);
    });
    return true;
}
void NativeQrExportQueue::stop(){
    Q_ASSERT(QThread::currentThread()==thread());
    state_->stopping.store(true,std::memory_order_release);
    pool_.clear();
    pool_.waitForDone();
}

} // namespace telegram_like::client::app_desktop
