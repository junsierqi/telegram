#include "files/prepared_file_content.h"
#include <QCoreApplication>
#include <QFile>
#include <QTemporaryDir>
#include <iostream>
#include <stdexcept>

namespace shared_files=telegram_like::client::files;

namespace {
void require(bool value,const char* message) { if(!value) throw std::runtime_error(message); }
void write(const QString& path,const QByteArray& bytes) { QFile file(path); require(file.open(QIODevice::WriteOnly),"fixture open"); require(file.write(bytes)==bytes.size(),"fixture write"); }
}

int main(int argc,char** argv) {
    QCoreApplication app(argc,argv);
    try {
        QTemporaryDir dir; require(dir.isValid(),"temporary directory");
        const auto smallPath=dir.filePath("small.txt"),largePath=dir.filePath("large.bin");
        write(smallPath,"Original small payload");
        auto small=shared_files::prepare_file_content(smallPath,1024); require(small.content.has_value() && small.content->backingPath().isEmpty(),"small cache mode");
        write(smallPath,"Changed"); require(QFile::remove(smallPath),"small remove"); require(small.content->read()=="Original small payload","small immutable content");
        const QByteArray data(2*1024*1024,'z'); write(largePath,data);
        auto result=shared_files::prepare_file_content(largePath,data.size()); require(result.content.has_value(),"large preparation");
        auto retained=*result.content; const auto cached=retained.backingPath();
        require(!cached.isEmpty() && QFile::exists(cached) && retained.memoryUsage()==0 && retained.size()==data.size(),"large content still retained raw RAM");
        require(QFile::remove(largePath),"large source remove"); require(retained.read()==data,"source removal invalidated snapshot");
        result.content.reset(); require(QFile::exists(cached),"copy lost backing ownership");
        auto device=retained.open(); require(device!=nullptr,"snapshot read device");
        retained={}; require(QFile::exists(cached),"open reader lost backing ownership");
        require(device->readAll()==data,"independent snapshot reader"); device.reset(); require(!QFile::exists(cached),"last release leaked snapshot");
        write(largePath,data); require(shared_files::prepare_file_content(largePath,data.size()-1).error==shared_files::PreparedFileError::TooLarge,"size limit");
        write(smallPath,{}); require(shared_files::prepare_file_content(smallPath,1024).error==shared_files::PreparedFileError::Empty,"empty file");
        require(shared_files::prepare_file_content(dir.path(),1024).error==shared_files::PreparedFileError::Unavailable,"directory accepted");
        require(shared_files::prepare_file_content(dir.filePath("missing"),1024).error==shared_files::PreparedFileError::Unavailable,"missing file accepted");
        result=shared_files::prepare_file_content(largePath,data.size()); require(result.content.has_value(),"damaged cache fixture");
        const auto damaged=result.content->backingPath(); write(damaged,"truncated"); QString error; require(result.content->read(&error).isEmpty() && !error.isEmpty(),"truncated snapshot silently uploaded");
        result.content.reset(); require(!QFile::exists(damaged),"failed cache leaked");
        std::cout << "prepared file content lifecycle,immutable content,memory bounds and failure checks ok\n";
        return 0;
    } catch(const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
