#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string>
#include <vector>
int WINAPI wWinMain(HINSTANCE,HINSTANCE,PWSTR,int) {
    std::vector<wchar_t> path(32768); const auto n=GetModuleFileNameW(nullptr,path.data(),static_cast<DWORD>(path.size()));
    if(!n || n>=path.size()) return 1;
    const std::wstring self(path.data(),n); const auto folder=self.substr(0,self.find_last_of(L"\\/"));
    const auto executable=folder+L"\\app_desktop.exe";
    std::wstring command=L"\""+executable+L"\" --ui-preview --conversation ref_user_hello_blake";
    STARTUPINFOW startup{}; startup.cb=sizeof(startup); PROCESS_INFORMATION process{};
    if(!CreateProcessW(executable.c_str(),command.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,folder.c_str(),&startup,&process)) {
        MessageBoxW(nullptr,L"Build app_desktop and deploy its Qt runtime first.",L"Desktop UI Preview",MB_OK|MB_ICONERROR); return 2;
    }
    CloseHandle(process.hThread); CloseHandle(process.hProcess); return 0;
}
