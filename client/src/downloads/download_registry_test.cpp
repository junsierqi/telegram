#include "downloads/download_registry.h"
#include "downloads/download_storage.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QTemporaryDir>

#include <iostream>
#include <stdexcept>

namespace {
using namespace telegram_like::client::downloads;
void require(bool value, const char* text) {
    if (!value) {
        throw std::runtime_error(text);
    }
}
void run(const QDir& parent) {
    QTemporaryDir fixture(parent.filePath("shared-download-registry-XXXXXX"));
    require(fixture.isValid(), "The owned registry fixture is unavailable");
    const QDir root(fixture.path());
    const auto metadata = root.filePath("metadata/index.json");
    auto primary = std::make_shared<DownloadRegistry>(metadata);
    auto archive = primary;
    require(primary->index() == archive->index() && &primary->tasks() == &archive->tasks(),
            "Views do not share index and task identity");
    const auto a = write_download(root.path(), "first.bin", "first bytes");
    const auto b = write_download(root.path(), "second.bin", "second bytes");
    require(a.ok() && b.ok(), "The owned registry files could not be written");
    require(primary->index()->record({"account", "peer", "a"}, a.path) &&
                archive->index()->record({"account", "peer", "b"}, b.path) && primary->index()->records().size() == 2 &&
                archive->index()->records().size() == 2,
            "A second view overwrote the first view's durable history");
    LocalDownloadIndex reopened(metadata);
    require(reopened.records().size() == 2 && reopened.find({"account", "peer", "a"}) &&
                reopened.find({"account", "peer", "b"}),
            "Shared history did not survive independent reload");
    QObject main_context, archive_context;
    int main_changes = 0, archive_changes = 0;
    primary->observe(&main_context, [&] { ++main_changes; });
    archive->observe(&archive_context, [&] { ++archive_changes; });
    primary->notify();
    require(main_changes == 1 && archive_changes == 1, "A view did not receive the shared change");
    primary->observe(&main_context, [&] { main_changes += 10; });
    primary->notify();
    require(main_changes == 11 && archive_changes == 2, "A duplicate subscription survived replacement");
    int expired_changes = 0;
    auto expired = std::make_unique<QObject>();
    primary->observe(expired.get(), [&] { ++expired_changes; });
    expired.reset();
    primary->notify();
    require(main_changes == 21 && archive_changes == 3 && expired_changes == 0, "An expired view callback was invoked");
    const auto id = primary->tasks().begin("account", "peer", "a", "first.bin", 1, true);
    const auto stop = primary->tasks().stop_source(id, "account");
    const auto ordinary = archive->tasks().ordinary_task("account", "peer", "a");
    require(ordinary && ordinary->id == id, "A second view did not find the existing ordinary transfer");
    QObject cancel_context;
    bool cancelled = false;
    primary->observe(&cancel_context, [&] {
        if (!cancelled && primary->tasks().mayCommit(id, "account")) {
            cancelled = true;
            archive->tasks().cancel(id, "account");
            archive->notify();
        }
    });
    primary->notify();
    require(cancelled && stop.stop_requested() && archive->tasks().active("account").isEmpty(),
            "Reentrant view cancellation did not stop the shared request");
    const auto old_main_changes = main_changes;
    primary->observe(&main_context, {});
    primary->notify();
    require(main_changes == old_main_changes,
            "A retiring view still received callbacks while its QObject remained alive");
    auto retained_index = primary->index();
    primary.reset();
    require(archive->tasks().finish(id, "account") && retained_index->records().size() == 2,
            "Origin view retirement dropped shared state or task cleanup");
    archive.reset();
    require(retained_index->find({"account", "peer", "a"}).has_value(),
            "A deferred index handle expired with its view");
}
} // namespace
int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    try {
        require(argc == 2, "Expected an owned existing output directory");
        const QDir parent(QString::fromLocal8Bit(argv[1]));
        require(parent.exists(), "The output directory is missing");
        run(parent);
        std::cout << "Shared frontend registry: index/task identity, durable rows, view observers, owner lifetime and "
                     "reentrant cancellation passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
