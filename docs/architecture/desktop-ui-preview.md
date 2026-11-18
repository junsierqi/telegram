# Desktop UI preview

From the repository root, double-click `preview-ui.cmd`. This opens the compiled
Qt desktop with `--ui-preview` and a local sample account, XZMQ. No server is
required. Chats, contacts, messages and channel configuration use an explicitly
selected in-memory preview adapter. Settings use the separate
`app_desktop_ui_preview` namespace; production account/cache files are not used.

Build first when changing source:

```powershell
cmake --build build-codex-verify --config Release --target app_desktop app_desktop_preview
.\preview-ui.cmd
```

Dark preview: `powershell -File scripts/launch_desktop_preview.ps1 -Dark`.
The launcher prefers this workspace's Release binary when it is not older than the relevant client source, assets and CMake files. It falls back to a fresh Debug binary; if neither is current, it asks for a rebuild. An explicit `-Binary` path selects that build directly. It also locates the installed Qt runtime. `-ResolveOnly` prints the selected path and arguments without opening a window.
The preview stays open until closed. Restarting resets sample conversation data.
Normal startup without `--ui-preview` continues to use the project backend.

Preview actions exercise frontend behavior. They do not prove server support,
official Telegram authentication, real calls, payments, SMS, or media delivery.
Unsupported provider operations return an explicit unavailable result.

The native Windows launcher is `build-codex-verify/client/src/Release/app_desktop_preview.exe`; it opens only the isolated preview. Use `-Login` with the PowerShell launcher to inspect welcome/QR/phone/code/password visual states. Ctrl+Q quits; closing may keep the application in the tray according to the local tray preference.

Native voice/call controls are present. Preview recordings generate local sample WAV data without enumerating or opening microphone hardware. Real microphone permissions, audio devices, call media and provider support remain unverified. Local contact notes/phone-sharing controls and folder/notification preferences do not prove server-side privacy or synchronization.

### 本轮可预览内容与边界

原生字体和93组图标、默认壁纸、54px顶栏/62px会话行、36–224px输入框、49px置顶栏、274px抽屉、资料栏和嵌套遮罩均已接入。设置包含通知、隐私、设备、数据存储、高级和账号隔离聊天文件夹；登录预览提供231个国家的搜索选择。语音消息可在本地预览中播放/暂停/定位；预览使用无声样本，不访问麦克风和扬声器。

通知外观和隐藏发送者/正文通过实际Qt布局测试，系统投递与提示音未验证。普通账号的密码保护、2FA、隐私执行、官方授权、语言包、贴纸/GIF与通话媒体需要后端或额外模块，界面明确显示不可用。

当前原图严格对比仍未通过，9个JPEG参考页的比例仍属推断；这些预览截图不能作为“全部像素完全对齐”的验收。完整明暗主题截图位于 artifacts/desktop-ui5-light 和 artifacts/desktop-ui5-dark。
