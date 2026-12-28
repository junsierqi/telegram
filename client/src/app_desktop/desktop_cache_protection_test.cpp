#include "app_desktop/desktop_local_passcode.h"

#if defined(Q_OS_LINUX) || defined(Q_OS_MACOS)
#include "app_desktop/desktop_cache_protection.h"
#endif

#include <QCoreApplication>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QTemporaryDir>

#include <iostream>
#include <stdexcept>

namespace desktop = telegram_like::client::app_desktop;

namespace {

constexpr char FixtureText[] = "owned protected cache fixture \0 with binary bytes";
const QByteArray FixtureData(FixtureText, sizeof(FixtureText) - 1);

void require(bool value, const char* message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}

struct OwnedKey {
    QByteArray record;

    ~OwnedKey() {
#if defined(Q_OS_LINUX) || defined(Q_OS_MACOS)
        if (!record.isEmpty()) {
            (void)desktop::remove_platform_cache_key(record);
        }
#endif
    }
};

int restore_fixture(const QString& filename, bool unavailable) {
    QFile file(filename);
    require(file.open(QIODevice::ReadOnly) && file.size() < 4096, "Owned restore fixture could not open");
    const auto object = QJsonDocument::fromJson(file.readAll()).object();
    const auto record = QByteArray::fromBase64(object.value("device_record").toString().toLatin1());
    const auto cache = QByteArray::fromBase64(object.value("cache").toString().toLatin1());
    auto key = desktop::restore_local_cache_key(record);
    if (unavailable) {
        require(key.isEmpty(), "Unavailable credential store restored a key");
        auto next = desktop::create_local_cache_key();
        require(desktop::protect_local_cache_key(next).isEmpty(), "Unavailable credential store published a key record");
        desktop::clear_local_passcode_key(next);
    } else {
        require(key.size() == 32 && desktop::open_local_cache(cache, key) == FixtureData,
                "Independent process did not restore the original protected cache");
    }
    desktop::clear_local_passcode_key(key);
    return 0;
}

void run_child(const QString& filename, bool unavailable) {
    QProcess process;
    auto environment = QProcessEnvironment::systemEnvironment();
    if (unavailable) {
        environment.insert("DBUS_SESSION_BUS_ADDRESS", "unix:path=/nonexistent/owned-cache-test-bus");
    }
    process.setProcessEnvironment(environment);
    process.start(QCoreApplication::applicationFilePath(),
        {unavailable ? QStringLiteral("--unavailable") : QStringLiteral("--restore"), filename});
    require(process.waitForStarted(5000), "Owned cache restore process did not start");
    if (!process.waitForFinished(15000)) {
        process.kill();
        process.waitForFinished(5000);
        throw std::runtime_error("Owned cache restore process exceeded its deadline");
    }
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
        std::cerr << process.readAllStandardError().constData();
        throw std::runtime_error("Owned cache restore process failed");
    }
}

} // namespace

int main(int argc, char** argv) {
    QCoreApplication application(argc, argv);
    OwnedKey owned;
    try {
        const auto arguments = application.arguments();
        if (arguments.size() == 3 && arguments[1] == "--restore") {
            return restore_fixture(arguments[2], false);
        }
        if (arguments.size() == 3 && arguments[1] == "--unavailable") {
            return restore_fixture(arguments[2], true);
        }
        require(arguments.size() == 1, "Unexpected owned cache component arguments");
        auto key = desktop::create_local_cache_key();
        auto other = desktop::create_local_cache_key();
        require(key.size() == 32 && other.size() == 32 && key != other, "Actual cache key creation failed");
        require(desktop::protect_local_cache_key(QByteArray()).isEmpty()
                    && desktop::restore_local_cache_key(QByteArray()).isEmpty(),
                "Malformed cache key input was accepted");
        owned.record = desktop::protect_local_cache_key(key);
        require(!owned.record.isEmpty() && !owned.record.contains(key), "Device key was not protected");
        auto restored = desktop::restore_local_cache_key(owned.record);
        require(restored == key, "Device key did not restore");
        desktop::clear_local_passcode_key(restored);
        const auto sealed = desktop::protect_local_cache(FixtureData, key);
        require(!sealed.isEmpty() && !sealed.contains(FixtureData)
                    && desktop::open_local_cache(sealed, key) == FixtureData,
                "Actual protected cache did not roundtrip");
        require(sealed != desktop::protect_local_cache(FixtureData, key), "Repeated cache protection reused its record");
        require(!desktop::open_local_cache(sealed, other) && !desktop::open_local_cache(FixtureData, key)
                    && desktop::restore_local_cache_key(sealed).isEmpty(),
                "Wrong key or wrong record type was accepted");
        for (const auto index : {qsizetype(0), sealed.size() / 2, sealed.size() - 1}) {
            auto changed = sealed;
            changed[index] ^= 1;
            require(!desktop::open_local_cache(changed, key), "Changed cache passed integrity checks");
        }
        require(!desktop::open_local_cache(sealed.first(sealed.size() - 1), key),
                "Truncated cache was accepted");
        QTemporaryDir temporary;
        require(temporary.isValid(), "Owned restore fixture directory failed");
        QFile file(temporary.filePath("restore.json"));
        require(file.open(QIODevice::WriteOnly)
                    && file.setPermissions(QFile::ReadOwner | QFile::WriteOwner),
                "Owned restore fixture was not private");
        const QJsonObject fixture{{"device_record", QString::fromLatin1(owned.record.toBase64())},
                                  {"cache", QString::fromLatin1(sealed.toBase64())}};
        const auto bytes = QJsonDocument(fixture).toJson();
        require(!bytes.contains(key.toBase64()) && file.write(bytes) == bytes.size(),
                "Owned restore fixture exposed the cache key or failed to write");
        file.close();
        run_child(file.fileName(), false);
#ifdef Q_OS_LINUX
        run_child(file.fileName(), true);
#endif
#if defined(Q_OS_LINUX) || defined(Q_OS_MACOS)
        require(desktop::remove_platform_cache_key(owned.record), "Owned native credential item was not removed");
        require(desktop::restore_local_cache_key(owned.record).isEmpty(), "Removed native credential item restored a key");
        owned.record.clear();
#endif
        desktop::clear_local_passcode_key(key);
        desktop::clear_local_passcode_key(other);
        std::cout << "[ok] actual protected cache and native key record, independent process restore, "
                     "record/key/integrity rejection and exact owned credential cleanup\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "[fail] " << error.what() << '\n';
        return 1;
    }
}
