#include "app_desktop/platform/local_file_actions.h"

#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QUrl>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#endif

namespace telegram_like::client::app_desktop::platform {
namespace {

bool absolute_local_path(const QString& path) {
    return !path.isEmpty() && !path.contains(QChar(u'\0')) && !path.startsWith(':') && QDir::isAbsolutePath(path);
}

bool readable_local_file(const QString& path) {
    if (!absolute_local_path(path)) {
        return false;
    }
    const QFileInfo file(path);
    return file.isFile() && file.isReadable();
}

} // namespace

bool open_local_file(downloads::FileOpenAction action, const QString& path) {
    if (!readable_local_file(path) || action == downloads::FileOpenAction::Confirm) {
        return false;
    }
#ifdef Q_OS_WIN
    const auto name = QDir::toNativeSeparators(path).toStdWString();
    if (action == downloads::FileOpenAction::ChooseApplication) {
        OPENASINFO info{};
        info.pcszFile = name.c_str();
        info.oaifInFlags = OAIF_ALLOW_REGISTRATION | OAIF_REGISTER_EXT | OAIF_EXEC;
        const auto result = SHOpenWithDialog(nullptr, &info);
        return SUCCEEDED(result) || result == HRESULT_FROM_WIN32(ERROR_CANCELLED);
    }

    SHELLEXECUTEINFOW info{};
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_FLAG_NO_UI;
    info.lpVerb = L"open";
    info.lpFile = name.c_str();
    info.nShow = SW_SHOWNORMAL;
    return ShellExecuteExW(&info) != FALSE;
#else
    return action == downloads::FileOpenAction::Open && QDesktopServices::openUrl(QUrl::fromLocalFile(path));
#endif
}

bool show_local_file_in_folder(const QString& path) {
    if (!absolute_local_path(path)) {
        return false;
    }
#ifdef Q_OS_WIN
    const auto name = QDir::toNativeSeparators(path).toStdWString();
    if (const auto item = ILCreateFromPathW(name.c_str())) {
        const auto result = SHOpenFolderAndSelectItems(item, 0, nullptr, 0);
        ILFree(item);
        if (SUCCEEDED(result)) {
            return true;
        }
    }
#endif
    const auto folder = QFileInfo(path).absolutePath();
    return QFileInfo(folder).isDir() && QDesktopServices::openUrl(QUrl::fromLocalFile(folder));
}

void postprocess_downloaded_file(const QString& path) {
    if (!readable_local_file(path)) {
        return;
    }
#ifdef Q_OS_WIN
    // Respect the current-user attachment policy. Alternate streams are optional on the destination filesystem.
    HKEY key = nullptr;
    DWORD value = 0;
    DWORD type = 0;
    DWORD size = sizeof(value);
    constexpr auto settings_path = L"Software\\Microsoft\\Windows\\CurrentVersion\\Policies\\Attachments";
    if (RegOpenKeyExW(HKEY_CURRENT_USER, settings_path, 0, KEY_READ, &key) == ERROR_SUCCESS) {
        const auto result = RegQueryValueExW(key, L"SaveZoneInformation", nullptr, &type,
                                             reinterpret_cast<LPBYTE>(&value), &size);
        RegCloseKey(key);
        if (result == ERROR_SUCCESS && type == REG_DWORD && size == sizeof(value) && value == 1) {
            return;
        }
    }

    const auto stream = (QDir::toNativeSeparators(path) + ":Zone.Identifier").toStdWString();
    const auto file = CreateFileW(stream.c_str(), GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return;
    }
    constexpr char zone[] = "[ZoneTransfer]\r\nZoneId=3\r\n";
    DWORD written = 0;
    WriteFile(file, zone, sizeof(zone) - 1, &written, nullptr);
    CloseHandle(file);
#endif
}

} // namespace telegram_like::client::app_desktop::platform
