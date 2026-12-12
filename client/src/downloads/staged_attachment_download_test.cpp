#include "downloads/staged_attachment_download.h"

#include "downloads/download_tasks.h"
#include "transport/control_plane_client.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QThread>

#include <exception>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace {
using namespace telegram_like::client;
void require(bool value, const char* text) {
    if (!value) {
        throw std::runtime_error(text);
    }
}
QByteArray read(const QString& path) {
    QFile file(path);
    require(file.open(QIODevice::ReadOnly), "The committed output is missing");
    return file.readAll();
}
QStringList files(const QDir& directory) {
    return directory.entryList(QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot);
}
std::string bytes() {
    std::string result(2 * backend::attachment_chunk_max_bytes + 19, '\0');
    for (std::size_t i = 0; i < result.size(); ++i) {
        result[i] = static_cast<char>((i * 37 + 11) % 256);
    }
    return result;
}
void run(const std::string& host, unsigned short port, const QDir& root, const std::string& phase) {
    transport::ControlPlaneClient provider;
    require(provider.connect(host, port) && provider.login("alice", "alice_pw", "desktop-stage").ok,
            "The actual output test could not authenticate");
    const auto expected = bytes();
    const QByteArray expected_bytes(expected.data(), qsizetype(expected.size()));
    const auto identity = root.filePath("attachment.id");
    std::string id;
    if (phase == "resume") {
        std::ifstream input(identity.toStdString());
        std::getline(input, id);
        require(!id.empty(), "The durable attachment ID is missing");
    } else {
        const auto uploaded = provider.send_attachment("conv_alice_bob", "Desktop stream", "stream.bin",
                                                       "application/octet-stream", expected);
        require(uploaded.ok && !uploaded.attachment_id.empty(), "The real attachment upload failed");
        id = uploaded.attachment_id;
        std::ofstream(identity.toStdString()) << id << '\n';
    }
    QDir output(root.filePath(QString::fromStdString(phase)));
    require(QDir().mkpath(output.path()), "The output root could not be created");
    const auto prepare = [&](QString filename, QString selected, std::stop_token stop = {},
                             transfers::AttachmentDownloadProgress progress = {},
                             std::optional<media::AttachmentItem> metadata = {}) {
        downloads::StagedAttachmentDownload result;
        std::exception_ptr error;
        auto* receiver = QCoreApplication::instance()->thread();
        std::thread worker([&] {
            try {
                result = downloads::stage_attachment_download(provider, id, output.path(), filename, selected, receiver,
                                                              stop, std::move(progress), std::move(metadata));
            } catch (...) {
                error = std::current_exception();
            }
        });
        worker.join();
        if (error) {
            std::rethrow_exception(error);
        }
        return result;
    };
    const auto success = [&](downloads::StagedAttachmentDownload& result) {
        require(result.transfer.ok && !result.transfer.cancelled && result.output,
                "The real stream did not prepare output");
        require(result.legacy_full_fetch == (phase == "legacy"), "Unexpected full-fetch fallback");
        const auto saved = result.output->commit();
        require(saved.ok() && read(saved.path) == expected_bytes, "The output was not committed exactly");
        require(!result.output->commit().ok(), "The staged output could be committed twice");
        result.output.reset();
        return saved.path;
    };
    auto completed = prepare("stream.bin", {});
    require(!QFileInfo::exists(output.filePath("stream.bin")), "Worker published a final file");
    const auto first = success(completed);
    auto collision = prepare("stream.bin", {});
    const auto second = success(collision);
    require(QFileInfo(second).fileName() == "stream (2).bin" && read(first) == expected_bytes,
            "Ordinary stream overwrote a completed file");
    const auto selected = output.filePath("selected.bin");
    require(downloads::write_selected(selected, "selected sentinel").ok(), "Selected sentinel missing");
    const auto stable = files(output);
    media::AttachmentItem descriptor{id, id, "stream.bin", "application/octet-stream",
        static_cast<std::int64_t>(expected.size()),
        QCryptographicHash::hash(expected_bytes, QCryptographicHash::Sha256).toHex().toStdString()};
    {
        auto verified = prepare("verified.bin", {}, {}, {}, descriptor);
        require(verified.transfer.ok && verified.output, "Matching metadata and SHA rejected actual downloaded bytes");
        verified.output.reset();
    }
    for (int field = 0; field != 4; ++field) {
        auto invalid = descriptor;
        if (field == 0) {
            invalid.sha256[0] = invalid.sha256[0] == '0' ? '1' : '0';
        } else if (field == 1) {
            invalid.size_bytes += 1;
        } else if (field == 2) {
            invalid.mime_type = "text/plain";
        } else {
            invalid.filename = "wrong.bin";
        }
        auto rejected = prepare("invalid.bin", selected, {}, {}, invalid);
        require(!rejected.transfer.ok && !rejected.output && rejected.transfer.error_code == "bad_attachment_payload"
            && read(selected) == "selected sentinel" && files(output) == stable,
            "Invalid downloaded metadata or SHA handed off output or changed the selected destination");
    }
    std::cout << "streamed integrity metadata/SHA and selected-file preservation passed\n";
    std::stop_source pre;
    pre.request_stop();
    auto cancelled = prepare("before.bin", {}, pre.get_token());
    require(cancelled.transfer.cancelled && !cancelled.output && files(output) == stable,
            "Pre-cancel created an output");
    std::stop_source mid;
    int progress_count = 0;
    auto partial = prepare("mid.bin", {}, mid.get_token(), [&](long long received, long long total) {
        require(received > 0 && received <= total, "Invalid real progress");
        ++progress_count;
        mid.request_stop();
    });
    require(partial.transfer.cancelled && !partial.transfer.ok && !partial.output && progress_count == 1 &&
                files(output) == stable && provider.profile_get().ok,
            "Mid-cancel left output or disconnected the account");
    if (phase != "legacy") {
        require(partial.transfer.received_bytes == backend::attachment_chunk_max_bytes,
                "Mid-cancel consumed more than the first bounded range");
    }
    std::stop_source last;
    auto final_cancel = prepare("last.bin", selected, last.get_token(), [&](long long received, long long total) {
        if (received == total) {
            last.request_stop();
        }
    });
    require(final_cancel.transfer.cancelled && !final_cancel.output && read(selected) == "selected sentinel" &&
                files(output) == stable,
            "Final-chunk cancel changed the selected file or leaked a temporary");
    downloads::DownloadTasks tasks;
    const auto task = tasks.begin("owner", "peer", QString::fromStdString(id), "selected.bin", 1);
    auto boundary = prepare("selected.bin", selected, tasks.stop_source(task, "owner").get_token());
    require(boundary.transfer.ok && boundary.output && read(selected) == "selected sentinel",
            "Preparing output replaced the selected file before acceptance");
    require(tasks.cancel(task, "owner") && !tasks.mayCommit(task, "owner"),
            "GUI cancellation was not accepted before commit");
    boundary.output.reset();
    require(files(output) == stable && read(selected) == "selected sentinel",
            "Discard after GUI cancellation left output or changed the selected file");
    require(tasks.finish(task, "owner") && !tasks.cancel(task, "owner"), "Retired task accepted cancellation");
    auto replacement = prepare("selected.bin", selected);
    require(read(selected) == "selected sentinel", "Save As changed its target during transfer");
    require(success(replacement) == selected && read(selected) == expected_bytes,
            "Save As did not commit the exact selected target");
    if (phase != "legacy") {
        const auto original_id = id;
        for (const auto* fault : {"offset", "server"}) {
            const auto negative = provider.send_attachment("conv_alice_bob", "Owned negative output",
                                                           std::string("fixture-") + fault + ".bin",
                                                           "application/octet-stream", expected);
            require(negative.ok, "The negative response attachment could not be uploaded");
            id = negative.attachment_id;
            const auto before_negative = files(output);
            auto rejected = prepare("rejected.bin", selected);
            require(!rejected.transfer.ok && !rejected.output && !rejected.legacy_full_fetch &&
                        read(selected) == expected_bytes && files(output) == before_negative,
                    "Malformed or partially failed range fell back or changed output");
        }
        id = original_id;
    }
    const auto before_failure = files(output);
    auto* receiver = QCoreApplication::instance()->thread();
    auto failed = downloads::stage_attachment_download(provider, id, first, "unwritable.bin", {}, receiver);
    require(!failed.transfer.ok && !failed.output && files(output) == before_failure,
            "Invalid output directory was accepted");
    {
        downloads::StagedDownload unsealed(output.path(), "unsealed.bin");
        require(unsealed.write("owned bytes") && !unsealed.commit().ok(), "Unsealed worker output was published");
    }
    require(files(output) == before_failure, "An uncommitted temporary was retained");
    for (const auto& name : files(output)) {
        require(!name.endsWith(".part"), "A temporary download leaked");
    }
    require(provider.profile_get().ok, "Downloads disconnected the account connection");
    std::cout << "Real Qt staged output: exact stream, collision, selected sentinel, pre/mid/final/GUI cancel, "
                 "cleanup, affinity and account continuity passed\n";
}
} // namespace
int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    try {
        require(argc == 5, "Expected host port output-root phase");
        const QDir root(QString::fromLocal8Bit(argv[3]));
        require(root.exists(), "Owned output root is missing");
        run(argv[1], static_cast<unsigned short>(std::stoi(argv[2])), root, argv[4]);
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
