# Telegram Desktop 对照检查与改进记录

目标：本工程使用自定义接口，前端忠实对齐 Telegram Desktop，并保留以后实现官方 provider 的边界。只读参考 D:/code/tdesktop，提交690d9209ee；lib_ui提交2485c73fa0d5bd387a218461467d048ba7203f6a。没有修改官方工程。

**当前不能认定全部界面一比一完成，也不能连接官方 Telegram 账号。** TASK-5 已覆盖本轮可独立实现的主要窗口、表单、设置、控件和本地交互；严格像素验收继续保留失败，后端与硬件验收按用户要求延期。

## 设置导航和键盘细节（2026-11-18，Pass266，部分完成）

- 原生设置导航按实际页面栈返回；搜索索引中的父级不是导航层级。修正之前过早认定“必须回隐私页”的判断，直接入口不强加父页面。无历史时隐藏返回按钮；有历史时返回只退出一页，关闭退出整层设置。
- 通用设置行补齐空格、Return、Enter释放时激活，忽略自动重复；隐藏、失焦和禁用取消待激活状态。按钮先加入父布局再显示，避免独立控件窗口闪动。预览批量计时器额外排除收藏夹的别名会话。
- Release浅深主题、两档各35状态、菜单、Windows通话／通知、深色2倍专项和接口7/7通过；35组暂存检查、641项输入／7份清单一致。SHA256：`5afe7e4a527ac7a81a100e33daa2095570b27de13f0d820a14cb59aa42575e01`。严格像素仍26失败／9未验证。程序已重新打开。
- 继续补定时发送和投票截止时间共用的原生日期时间／日历窗口，再接投票等三点菜单窗口。后端相关验收仍延期，未认定全部UI完成。

## 全局自动删除设置（2026-11-18，Pass265，部分完成）

- 补齐原生“Auto-Delete Messages”页面及聊天内入口：默认周期、自定义时间、首次启用确认、已有聊天选择和状态图标；原始动画180帧、100像素画布及三档资源保留来源和像素哈希。取消保留选择，默认设置不改写已有聊天，预览新群组继承默认值，批量更新先检查全部权限。
- 资料页退出操作复用已加保护的处理逻辑；修正上一批错误截图的动画等待。截图检查发现的多余布局和动画白色方块已修复，并加入高缩放透明背景检查。
- Release完整浅深主题、两档各35状态、菜单、Windows通话／通知、自定义接口7/7和深色2倍专项通过；35组源码／资源、641项输入及7份截图清单一致。SHA256：`7d9110ba803c77f24e1f056717473d4ac56816cbe64d2119c85a76cdb253de4f`。严格像素仍26失败／9未验证。
- 默认值目前仅在独立预览provider生命周期内保存；正式服务端到期删除、远程聊天目录和完整管理员权限未验收。直接入口的返回层级、设置页关闭行为和计时器行Enter操作继续修正，之后补投票等窗口；全部UI任务仍在推进。

## 清空历史和删除聊天弹窗（2026-11-18，Pass264，部分完成）

- 右上角菜单接入原生320像素确认框，区分普通用户、群组和收藏夹；补齐破坏性按钮、复选框、提示和自动删除链接。联系人特殊字符、取消、草稿保留及其他会话草稿隔离均已检查。
- 删除／清空目前仅操作独立预览数据；正式后端和“同时为对方删除”仍未实现，不会假报成功。自动删除子窗口支持取消、保存、禁用；说明中的全局设置入口继续补齐。
- Release浅深主题、两种缩放各35状态、Windows菜单／通话／通知和接口7/7通过；34组源码／资源及628项输入、6份截图清单一致。SHA256：`0c8f5d9f36a06951977d2761ae08ffc1bd5f832a5386571e696535990147459a`。严格像素仍26失败／9未验证。错误截图的复选框动画未等待稳定，不作为选中态静态验收；下一批修正该截图等待。
- 继续全局自动删除设置、资料页旧退出路径保护，以及投票、壁纸、举报等菜单后续窗口。没有认定全部菜单或全部UI已对齐。

## 菜单创建条件和限时静音（2026-11-18，Pass263，部分完成）

- 补齐 Self／普通 bot 投票、Premium 的 Create Checklist、未开始 bot／受限创建及频道不显示 Checklist 等来源条件，使用原始 menu/select 图标。按账号、provider、会话隔离 Premium 状态，拒绝不匹配账号结果；正式接口异步预取，打开中的菜单不重建。
- Unmute 右侧补上原生剩余时长，覆盖一分钟以内、年及永久静音边界。13个场景、实际 Premium 菜单、账号不匹配恢复和边界检查通过；浅深色菜单截图已复查。
- 暂存34组、628项输入和6份截图清单一致；两种缩放各35状态、完整浅深主题、Windows Calls／通知和自定义接口7/7通过。SHA256：`4fa34f2e10760ac42dd5fe519e265c3f6dfc9e5db7067c35b5aa67fb0a67a2e9`。严格像素仍26失败／9未验证，后台真实权限和 Premium 更新未验收。
- 继续补灰色操作项的原生窗口，先做清空历史／删除聊天；管理员、特殊 bot／service／forum 等权限变体及发送选项、日期时间窗口仍未完成。

## 右上角三点菜单基础修正（2026-11-18，Pass262，仍未完全对齐）

- 用户指出各类聊天共用三个条目；已确认并替换为按 user／group／supergroup／channel／Saved Messages 区分的基础菜单。使用原始图标、34像素行高、14像素分隔区、深色专用菜单色值及右上角定位；保留按钮展开状态，静音子菜单复用原生时长窗口和已有接口。
- 补充旧聊天／旧 provider／旧会话菜单拦截、迟到状态结果隔离及退出确认后重新检查目标，避免旧操作更新新界面或误操作另一个聊天。实际独立预览数据验证通过；真实权限和后端验收未完成。
- Release 专项、完整浅深主题、两种缩放各35状态、Windows Calls／通知、自定义接口7/7通过；暂存34组、625项输入及6份截图清单一致。SHA256：`677a122fe85fa1697188dfd1b029cd133e1dd67abf8cd86e4b0eea8915ba1daf`。原始菜单截图已复查，严格像素仍26失败／9未验证。
- **菜单内容仍不完整**：继续对照时确认 Self／Bot 投票、Premium 待办列表等条件分支仍缺失；权限相关变体及灰色操作项的原生窗口也要继续做。这些未被本次基础菜单回归接受，整体任务继续，发送选项和日期时间窗口仍在清单中。

## 接听开关的跨页一致性（2026-11-18，Pass261，部分完成）

- 预览中的媒体页和通知页改用同一个原生开关组件及按账号隔离的设置。修正媒体页始终禁用、始终显示开启及开关间距不同的问题；已有页面同步状态和辅助描述，旧会话操作被拦截。正式后端仍禁用授权入口，真实授权和通话引擎未验证。
- 实际跨页、即时同步、重新打开、旧会话和正式入口禁用检查通过，浅深色开关截图已复查。暂存34组、612项输入及6份截图清单一致；两种缩放各35状态、完整浅深主题、Windows Calls／通知、自定义接口7/7通过。Release SHA256：`0f0cd5d7da307c945ee18e198e0a22b755e3e98d7b5f81f3ee00ac7fc010dbe9`；严格像素仍26失败／9未验证，整体未完成。
- 下一项修正发送选项的静音／日历图标和 Saved Messages 的提醒菜单，再继续原生日期时间界面。

## 通用菜单与输入框菜单（2026-11-18，Pass260，部分完成）

- 通用菜单对齐原生33／34像素行高、8／5像素外边距、11像素分隔区、156–300像素宽度、原始子菜单箭头和右侧开关。保留 QAction、快捷键、勾选、子菜单与无关控件的原有处理；Calls、通知、照片编辑和通话设备专用菜单单独保留。
- 移除两处旧菜单样式覆盖，修正 Qt 样式表绕过自绘与快捷键宽度重复计算；标准输入框菜单按原生包装逻辑忽略系统编辑图标。复用已有开关绘制，并检查实际像素，未仅凭尺寸判断通过。
- 暂存导出34组检查、612项输入和4份截图清单一致。两种缩放各35状态、完整浅深主题、Windows Calls／通知和自定义接口7/7通过，原始菜单截图已复查。Release SHA256：`5cb94a582ef96e3d2a15f875fb3afd0692c75cc7709cedb1c02f4ce5ce465a45`。预览已重开，移动端原有修改保留；严格像素仍26失败／9未验证。
- 下一步继续修正预览媒体页的接听开关联动，以及发送选项图标和定时发送界面；整体任务未完成。

## 通知发送按钮的原生角色与空输入（2026-11-18，Pass259，部分完成）

- 内联发送按钮改用与主聊天共用的原生historySendIconFg角色，精确绘制36像素按钮内的24像素图标，位置6／6；避免通用工具按钮按压位移及未配置的效果。空输入保持原生蓝箭头，点击／Ctrl+Enter空白输入在消息和后端修改前返回。
- 四主题实际箭头像素、按压前后图像一致性、空白提交与草稿保护通过；完整浅／深色、两种缩放各35状态、菜单、Windows通知／Calls和自定义接口7/7通过。609项输入、六份截图与独立暂存34组检查一致。SHAd565e9697b8b98d02cc25f20281063f6eae4304dd9dd4a785de3ab153281ce22，移动端未动，预览保留。
- 严格像素仍26失败／9未验证。主界面、General和资料页原图重看显示主要比例已接近，样例头像、内容、日期、生日提示及背景上下文仍影响整体像素；不修改阈值或掩盖报告。下一步继续修复已确认的旧上下文菜单行高／间距，再推进逐页检查。

## 已显示通知的隐私与主题刷新（2026-11-18，Pass258，部分完成）

- 将已有通知接入统一渲染刷新入口，Name／Text设置立即隐藏或恢复正文、标题、头像及日历／群组标记，并同步无障碍文字；已显示窗口跟随四套主题更新，修正正文和渐变／回复按钮的图层顺序。
- 保留窗口与输入框身份、回复草稿、选区和编辑时暂停关闭状态；旧会话通知在刷新时关闭。没有重建窗口或更改窗口标志，复用既有输入和回复路径。
- 最终258专项、完整浅／深色、两种缩放各35状态、菜单、Windows通知／Calls、自定义接口7/7通过；609项输入、六份截图与独立暂存34组检查一致，移动端未动。SHA256为`9000b288b0405cf752b63f6bb4657bdecb9fbbc25bd6dfcdae8fcf560d7333c7`。原始截图已复查，严格像素仍26失败／9未验证。
- 下一项已确认发送图标在深色主题中使用了通用主色，未精确采用原生historySendIconFg角色；空输入按钮和按压行为还要按源码检查。后续继续较大页面静态对照，整体未完成。

## 通知标题标记与例外管理（2026-11-18，Pass257，部分完成）

- 使用原版群组／频道小图标、18像素日历、Reminder及Saved Messages头像，补齐关闭按钮右键和拖出取消；补做跨聊天保留草稿、旧会话迟到回复结果拒绝的实际Qt检查。
- 预览中补齐按分类筛选的364像素例外搜索框、方向键／首次Escape清空、原生静音和提示音菜单、56像素Muted／Unmuted列表、Remove链接及多条例外时的删除全部确认。已有例外菜单补上查看资料入口，实际跳转复用现有资料页。模型按预览账号／分类隔离，正式后端入口继续禁用，不伪造服务器能力。事件、来电、角标和Focus行只在预览样例中启用。
- 最终257b专项、完整浅／深色、两种缩放各35状态和菜单检查通过；Windows通知／Calls及自定义接口7/7通过，609项输入、六份截图与独立暂存34组检查一致。Release SHA256为`e5ea5514eff0596cf06aa6a638eed3b8c4ad83b6178018d1d8843be9bfc4c0b7`，资源557项、支持文件13项。原始截图已复查，严格像素仍26失败／9未验证，移动端原有修改未动。
- 后续已确认：当前实际通知窗口的隐私文字与配色仍缓存于创建时，不能随设置即时刷新，需要继续修复；机器人／论坛／话题元数据、真实定时投递、权威例外持久化与硬件验收仍未完成。整体任务继续推进。

## 实际通知弹窗与内联回复（2026-11-18，Pass256，部分完成）

- 实际弹窗对齐320×80、206像素正文、匿名标题／正文／原始Logo、10像素关闭图标、20像素点击波纹、40像素原始渐变和200毫秒REPLY动画。按钮与已有对话框共用14像素半粗体、文字外加30像素及悬停样式；原始资源现551项、13项支持文件。
- 回复在弹窗内展开282×36–72输入区及36像素发送按钮，支持Enter／Ctrl+Enter、Escape、4096字符上限、编辑时暂停关闭。复用既有回复请求和消息pending／resolve／fail路径，失败保留草稿，主聊天输入不被改写；隐私／只读／旧会话操作受保护。真实通知、富文本／emoji及官方provider验收仍未完成。
- 最终256b浅色／深色专项和完整前端回归通过，两种缩放各35状态、文件下载实际绘制及菜单回归通过，Windows通知／Calls专项及自定义接口7/7通过。Windows专项环境请求scale=1，实际通知截图为560像素宽／320逻辑宽，即DPR1.75，不标作DPR1。603项输入及六份截图指纹一致，独立暂存导出34组检查通过。Release SHA256为`8184327fd19fd7be4648719dee22d410014b77a23da01b3eafc63d688ba7c5b6`。
- 严格像素报告仍26失败、9未验证，整体继续未完成。通知例外、能力样例及其余界面细节继续推进，预览保留运行，移动端原有修改未动。

## 文件下载原始图标（2026-11-18，Pass255，部分完成）

- 修复文件卡片调用download却没有原始资源映射导致圆形按钮空白的问题，补入原版history_file_download的1×／2×／3×文件，保持32像素画布及原始字节，复用现有绘制器。资源现为548项、13项支持文件。
- 新增直接native_icon、顶部按钮及共享原生菜单的字面量引用检查：修复前46处引用、37个键中有1项缺失，修复后全部解析；动态键与真实像素仍需各自验证。
- 34组源码／资源检查通过，Release完整浅色回归74.248秒通过，Windows DPR2的35状态及菜单回归通过。没有把文件卡片原版像素或全部UI标为通过；实际通知弹窗、例外及其余界面继续推进。移动端原有修改保留。

## 分类静音／提示音菜单与旧会话保护（2026-11-18，Pass254，部分完成）

- 分类通知已开启时打开原生静音菜单，关闭时直接恢复；右键可查看菜单。补齐Select tone、声音开关、最近时长、Mute for...、永久静音／Unmute及原始图标；同一菜单行控件供Calls复用，并修复Calls“Show in Chat”使用未映射图标键的问题。
- 增加320×302时长滚轮、More／Custom、320×197天／小时／分钟输入，包含范围、数字转交、跨字段退格、滚轮回绕、取消和到期恢复。输入框按原生整数三等分，各80像素宽；移除Qt额外边距并对齐单位、底线及150毫秒动画。
- 增加364像素Notification Sound，Default／No sound／音量先保留草稿，Save后应用已有本地设置；上传和真实音频播放不报告成功。分类时限也是设备本地偏好，服务器全局通知默认值仍待provider支持。旧通知和提示音窗口不能跨会话继续修改输入或偏好。
- 最终Pass254c浅色DPR1／深色DPR2专项5.178／6.857秒，完整回归70.883／97.225秒通过；Windows通知专项8.332秒、Calls专项9.563秒，两个缩放各35状态、自定义接口7/7通过。Release SHA256为`5fd2c778b575ecc3daa4261d6cbce632c08038d334021a92c8b0b3c83513139f`，当前545项资源、13项支持文件。最终菜单、提示音和自定义时间截图已复查；独立暂存检查33/33通过，597项编译输入及六份截图源码指纹一致。移动端两处原有修改不在提交中。
- 新的严格像素报告仍为26失败、9未验证，整体继续未完成。原生图标调用检查另确认文件下载键未映射，会出现空白圆形按钮，下一步修复；实际通知窗口的标题、关闭、悬停和内联回复、通知例外及能力样例仍需继续对齐。最终预览已保留运行，移动端原有修改未动。

## 通知页、分类与位置预览（2026-11-18，Pass253，部分完成）

- 将原有七行通知设置替换为原生分组、Dino消息预览和Name／Text联动、48像素分类分区、Reactions来源及320×186选择框、分类音量、显示器选项、300×229位置图和1–5条数量滑杆。显示器悬停呈现不抢焦点的320×80样例，离开后收起；中间区域不会误当成四角。
- 修复资料侧栏“通知设置”入口会静音聊天的问题，Security入口改用原生Privacy页。隐藏姓名时始终隐藏正文，兼容旧的矛盾配置；分类声音开关、静默消息、任务栏提示和弹窗开关分别进入既有通知逻辑。真实声音／系统提示效果仍未硬件验收。
- 新增20项官方原始资源，当前530项资源、13项支持文件。人工截图检查发现原始monitor灰度PNG不能直接按alpha着色，改为复用共用覆盖蒙版转换并增加透明度／DPR断言；最终截图的外框、配色和图标已复查。资源文件本身保持原始字节。
- 最终Pass253f浅色DPR1完整回归74.084秒、深色DPR2完整回归95.098秒；通知专项3.616／4.256秒，Windows通知专项5.606秒、Calls专项11.127秒，Windows DPR2与offscreen DPR1各35状态、自定义接口7/7通过。Release SHA256为`a7eb8a9366c08a6ff3c806a656b0c1c66c78b084c8eea80a1d9391bc209c185b`。源码／资源独立暂存导出检查33/33通过，582项编译／截图输入与暂存、工作区和导出副本一致；六份截图manifest的源码指纹一致。原有两处移动端修改保持原字节且不在提交中。
- 原生分类静音菜单、静音时长／提示音／例外表单、旧实际通知窗口标题／关闭／悬停细节仍需继续。没有provider的账号事件、接听偏好、系统通知和真实多屏投放不报告成功；本地预览的显示器和音量仅为隔离界面模型。
- 新的严格报告仍为26失败、9未验证；尺寸契约通过不能替代像素验收。整体UI对齐继续进行中，未finalize。预览已重新启动并保留运行。

## 通话标题栏与常用反应选择（2026-11-17，Pass252）

- 通话窗口改为标题栏覆盖内容，移除额外24像素占位，整体尺寸和最小尺寸对齐720×540／380×520。
- Chat Settings增加双击反应旁的40像素常用反应按钮，以及364像素Quick Reaction选择页：独立消息预览、当前选中标记、Save／Cancel和账号隔离。保留原来的Reply／React选择；保存前不写入偏好，账号或会话变化后拒绝旧表单保存。
- 当前使用工程已有的五种反应；官方完整目录、会员自定义表情和动画待provider支持。新增3张原始player_check图标，当前510项资源、13项支持文件。补齐预览上下10像素留白、原生页脚、无边框预览和按当前DPI绘制的表情，移除新增控件的多余系统tooltip。
- 最终Pass252e浅色DPR1完整回归66.527秒、深色DPR2完整回归94.115秒通过；Windows DPR2和offscreen DPR1各35状态、Windows Calls专项12.748秒、自定义接口7/7、暂存代码独立导出检查32/32通过。562项构建输入哈希一致，Release SHA256为`620ab9491d281809a381d0bb0330bc0c71abfa03f8ac5b4ae0fe5942b257f242`。
- 扩展浅色完整回归时发现旧头像检查的DPR1坐标取样偏移：修正round到floor的像素映射，并保存原始前后截图；头像实际绘制和原有精确颜色要求未改动。严格对照仍为26失败、9未验证，整体UI继续未完成。

## 通话窗口继续对齐（2026-11-17，Pass250–251）

- 修正通话窗口头像、姓名、状态和底部按钮的源码尺寸与位置，采用68×79完整点击区，补齐Mute／Unmute、Start Video／Stop Video文案和对应黑白状态；来电按Camera、Decline、Answer、Mute排列。Calls列表与选择页图标另修正1像素居中偏移。
- 补齐摄像头／音频设备箭头及深色选择菜单，接入既有本地设备设置；原始图标增至507项资源、13项支持文件。共用单选控件仅对通话菜单启用原生通话配色。
- 补齐Screencast入口与选择页布局、默认选择、互斥切换和取消。预览来源没有实际捕获帧；生产服务不展示样例来源。真实共享、系统音频、设备采集和通话媒体仍未验证，不能报告成功共享。
- 最终Pass251c深色DPR2／浅色DPR1 Calls专用检查通过，完整预览91.150秒通过；Windows DPR2和offscreen DPR1各35状态、自定义接口UI流程7/7、暂存代码独立导出检查31/31通过，559项构建／截图输入哈希一致。Release SHA256为`21be8d74b9997a36324d5c47f72f7fff85094c0a2265a2dfe6fc241c352d64d1`。严格对照仍为26失败、9未验证。通话状态推送、已接通时关闭窗口改为隐藏和通话栏仍待后续处理，整体像素对齐继续未完成。

## 最新 Calls 入口和记录列表对齐（2026-11-17，Pass249）

- 用户指出Calls差异后，实际Windows界面确认原入口打开的是旧Settings侧栏，暴露设备ID、call_id及FSM日志；此前不能称为Calls已对齐。本轮已替换为独立Calls弹层，修正前后证据为`desktop-page-pass249-calls-before.jpg`和`desktop-page-pass249c-calls-after.jpg`。
- 依据官方Calls::ShowCallsBox、PeerListController和lib_ui样式，采用364像素宽、48像素标题区、37像素新通话入口、56像素记录行、42像素头像及原生时间/分组/呼入呼出和未接图标。记录主体与右侧音频/视频重拨分开命中；打开聊天、重拨和关闭入口均为实际Qt交互。
- 右上角和记录菜单改用原生13像素字体、54/8文字起点、15/5图标起点、字体高度加16的行高、156至300像素宽、5像素上下留白和8像素圆角；Clear All使用真实警示文字色。清空包含Delete for everyone及取消/确认，空记录不显示Clear All。Show in Chat使用已有的原始专用图标。
- New Call提供原生联系人列表与选择标签、独立音频/视频选择、搜索保留选择、Enter切换首个结果及上次视频偏好。截图等待150/160毫秒源动画完成后采集，分开保留正常选择与服务不可用状态。关闭后的联系人回调检查窗口、provider和会话代次。
- 历史记录、删除和清空目前仅在隔离预览中演示；正式provider没有历史接口时明确显示不可用，不伪造“无记录”。单联系人通话复用现有接口并传递音视频类型；会议和链接能力未实现时明确反馈不可用。原生100人上限只作为预览源码样例，未宣称本服务具备该能力。
- 新增12项原始PNG图标，当前为501项资源、13项支持文件，八组资源核验通过；原有图像、字体及许可证字节保留。Emoji导入器已修正只在所属位置重建清单，避免移动后续模块；旧Calls路由检查同步改为验证新入口。
- 最终Release SHA256为`765aeaf706fe3bf7ac117b47eb79d92e3cdc379541c883c14cfd0e4e75febfb6`。Calls专用深色DPR2、浅色DPR1及Windows原生DPR1交互通过；完整暗色DPR2预览88.686秒通过，Windows DPR2和offscreen DPR1各35状态、TCP UI流程7/7、源码22项通过。实际Computer Use复查了菜单入口、列表及警示菜单。Windows Qt原始菜单PNG透明边角正常；工具合成图的透明角边缘不用于像素验收。
- 新Calls界面没有提供的原始对应PNG，当前验收依据官方源码尺寸、实际控件及截图人工检查。最新严格报告[Pass249c](../../artifacts/desktop-page-pass249c-strict-dpr1.json)仍为26失败、9未验证，不能认定整体一比一完成。
- 独立通话窗口仍有按钮顺序、动态文案、设备菜单和状态等差异，接下来继续修正；收藏反应选择器、表情贴纸及其他旧面板入口也继续核查。TASK-5 / REQ-5保持进行中，官方服务与真实硬件验证延期，移动端修改保留。

## 此前聊天设置对齐（2026-11-17，Pass248）

- 已完成本地基线提交`4fc2db4`（接口与同步基础）和`de9eeea`（桌面UI、原生资源及预览），未推送。移动端两处修改继续独立保留。
- 对照官方`settings/sections/settings_chat.cpp::SetupMessages`及原始语言资源，补齐“Reply with double click”和“Send reaction with double click”：14像素字体、32像素行高、12像素组间距，默认回复。单选组与发送方式互相独立，关闭重开后恢复选择。
- 双击反应使用当前账号的本地收藏反应设置，通过已有provider反应接口发送和移除；当前自定义协议默认值为`+1`。不改动回复文本、光标选择区或自定义反应输入。收藏反应按钮与选择器仍未补齐，不将这两行视为完整聊天设置验收。
- 反应目标改为以当前聊天模型为准，校验消息归属及未删除状态，避免隐藏的旧会话字段把请求路由到错误聊天；异步回调同时检查provider及会话代次。原有非左键与无效消息保护保留。
- 最终Release SHA256为`a53d3ddfffa216a06799175af931df435f5bf2fddcc01156b57e173bb88e0c99`。完整暗色DPR2预览通过（82.561秒，原360秒限时），Windows原生DPR2与offscreen DPR1各35状态、本地TCP UI流程7/7和源码22项通过。实际截图检查新增文字与单选行无截断；没有原始聊天设置截图，新增行仍按官方源码逻辑尺寸及交互验证。
- 初次回归发现旧反应函数读取隐藏会话字段，已修正；随后完整回归发现新增测试遗漏还原其他聊天的选择区草稿，已修正测试的完整草稿还原，未修改正常工作的聊天焦点行为。两次失败记录保留，最终通过记录为Pass248c。
- 最新严格报告：[Pass248c](../../artifacts/desktop-page-pass248c-strict-dpr1.json)，仍26失败、9未验证；尺寸检查通过不代表像素通过。TASK-5 / REQ-5仍在进行，下一项为收藏反应选择器及表情、贴纸等细节，官方provider、真实账号、硬件和服务依赖继续延期验证。

## 阶段提交检查（2026-11-17，Pass247）

- 用户已授权将复核后的内容整理为本地阶段提交；不推送。接口和同步基础提交为`4fc2db4`，在独立导出的实际暂存目录中完成无Qt构建、Store 23/23及服务端流程3/3检查。桌面UI、资源、许可证、启动器、检查脚本和任务记录随本记录所在提交保存；阶段提交不代表全部UI验收完成。
- 22个桌面代码、脚本和文档文件统一为LF，逐字节比较确认只移除了CRLF中的CR。移动端ChatPage.qml和Theme.qml内容哈希保持原样，未纳入本次提交。
- 独立目录复查发现联系人资源导入器将机器绝对路径写入8项清单元数据，导致换目录核验失败。已改为仓库相对路径；其余原生资源文件字节全部保持一致。修复后，实际暂存内容独立导出的7组资源核验全部通过，仍为489项资源及13项支持文件。
- 最终Release SHA256为`0d50c5a401fd7a1d36081cecaeffcd2dc0353d76e440d219f6fa3dd4a28a24d2`。完整暗色DPR2预览通过（85.069秒，原360秒限时）；Windows原生DPR2和offscreen DPR1各35状态通过，保留菜单、非左键/已删除消息回复和输入焦点回归。预览采用隔离的内存provider，不代表正式后端或硬件验收。
- 源码检查22项通过，独立暂存目录22项亦通过；接口同步契约5/5及本地TCP UI流程7/7通过，后者在清单元数据修复前运行，生产控制器代码此后未改变。原生资源空白保留原样；preview_backend.cpp末尾有一处不影响行为的空行，不将全量diff空白检查记为通过。
- 最新严格报告：[Pass247b](../../artifacts/desktop-page-pass247b-strict-dpr1.json)，仍26失败、9未验证；布局尺寸检查通过，不能代替像素验收。官方provider、真实账号/硬件及服务依赖继续延期。TASK-5 / REQ-5仍在进行，下一步补齐聊天设置的双击操作及表情、贴纸等原生细节，并保留菜单回归。
- 下方Pass246及更早记录为当时证据，其中“尚未提交”等描述不代表本次阶段提交后的状态。

## 此前续作检查（2026-11-17，Pass246）

- TASK-5仍在进行，不能认定全部UI一比一完成。最新Release构建SHA256为`c9c7105cfffb4935223672c19c77125167da25b6de8256c1e8853aa2ce6c2f82`。
- 本轮修正登录顶部返回/设置按钮、高窗口General顶部间距、手机号错误提示的位置与清除行为，以及FAQ列表行和打开动作。菜单保留实际Qt鼠标事件和额外tooltip窗口回归检查。
- General已改为自然高度691像素；矮窗口中限制到可见区域、使用覆盖式滚动条，底部项目可完整滚到，贴底圆角正确。实际像素和缩放恢复检查通过，四个无关弹层与237b截图逐像素一致。
- “关于”已替换为专用原生布局弹层：390像素宽，版本行、三段带链接文字、34像素关闭按钮，四种主题实时更新。预览使用参考文案，正式账号使用真实版本和资源归属说明。没有原始About截图，因此该页只通过源码逻辑尺寸和交互检查。
- 通用提示和确认框已从标准QMessageBox改为原生320像素客户区弹层，采用14像素文字、22像素行高和固定按钮栏。长文字可滚动；确认、取消、默认“否”按Enter及按Escape的返回语义经过本地样例检查。未执行真实后端删除等操作。“关于”四种主题与239b截图逐像素一致。
- 十一处确认入口已改为具体操作文案和“取消”，警示按钮使用已导入的原生调色表，含半透明深色涟漪。联系人删除的三个入口已统一为48像素头像、原生标题和带姓名提示，保留编辑页取消草稿、异步禁用、失败重试和成功清理逻辑；修复隐藏操作按钮无所属窗口和自动尺寸收窄问题。普通提示框和“关于”截图保持一致。
- 聊天设置的发送区域已改为原生Messages标题、两种完整发送文案、14像素字体、32像素行高和原生文字间距。共用分组标题已对齐14像素半粗字体、42像素高度和源码基线，四种主题的实际文字颜色检查通过；缺失的消息操作和贴纸表情选项仍未补齐。
- 菜单页脚已补齐产品、版本链接和原生分隔符，修正分段取整造成的文字位置偏差；正式账号显示本程序的真实名称与版本。同一Windows/DPR2环境的页脚区域诊断差异从1.72%降至1.16%，仅代表该区域，不是整工程还原率。初次混用渲染环境的比较已作废，外部浏览器跳转未执行验证。
- 22项源码检查、Debug/Release编译、完整Release暗色DPR2预览（81.928秒）、Windows原生DPR2和offscreen DPR1各35状态功能检查通过。新增回复事件及焦点保护通过最终回归。功能通过不等于视觉通过。
- 当前资源为489项及13项支持文件；七个导入器本次Pass246重新核验全部通过。
- 最新严格报告：[Pass246](../../artifacts/desktop-page-pass246c-strict-dpr1.json)，仍26失败、9未验证。高窗口General在238e的原生2x同坐标诊断差异像素占比从Pass234约6.00%降至1.72%，这不是整工程还原率。
- 用户已实测245c并明确确认菜单没有闪动，246c保留自动菜单回归并通过。官方provider、硬件和服务依赖仍延期验证。
- 最新细节以[desktop-ui-trace.md](desktop-ui-trace.md)为准。下文保留早期TASK-5基线，旧资源数、构建SHA与截图目录属于当时证据。

## 本地改动提交前复核（Pass246）

- 用户已实际使用245c版本，明确反馈菜单没有闪动；这一项人工复验通过。此前“等待用户观察”的历史记录由本条补充，不代表所有界面已完成。
- 本次确认并修复右键/中键双击错误触发回复、已删除或无效消息可成为回复目标、双击回复后输入框未取得焦点。新增实际Qt视口事件及回复控制器回归；不在本轮扩展双击反应等新UI功能。
- 重新编译Store测试目标后23/23通过。旧Release测试程序仅20项，不能作为当前源码验证结果。接口同步契约5/5、临时本地TCP服务端UI流程7/7、源码检查22项、资源核验7个脚本通过。最终Release完整交互及两种缩放各35状态通过，精确版本与证据见trace。
- 工作区包含36个已跟踪修改和562个未跟踪文件（含资源与任务记录），约30MiB新增文件；接口、桌面、移动端改动混合，不能只提交main.cpp。必须随桌面实现纳入backend接口头、desktop_assets/desktop_widgets/preview_backend、资源与许可证、CMake和启动器及对应校验脚本。
- 建议修复回归通过后先整理阶段提交，再继续余下UI对齐。按依赖拆分接口/同步基础与桌面UI/资源，相关测试和文档随实现提交；移动端改动独立处理。提交前整理换行符噪声，使用明确文件清单，避免直接git add .混入未审查内容。当前未执行提交。
- 仍有双击反应设置、表情与贴纸等原生项目缺口，严格像素门禁26失败/9未验证尚未关闭。阶段提交是可回退的开发节点，不是全部UI一比一完成声明。

## 早期TASK-5基线范围

| 范围 | 本轮改进 |
|---|---|
| 资源与主题 | 官方Open Sans四种字形、93组图标键、默认浅色壁纸图案/渐变、主题颜色；244项资源含哈希、来源、许可 |
| 主窗口 | 54px顶栏、62px聊天行、1px分隔线、响应式三栏/窄窗返回、原生标题栏和托盘入口 |
| 消息与输入 | 私聊/群/频道头像规则、宽度重排、底部对齐、行内时间、日期/未读分隔、回复/转发/反应；36–224px输入框与46px操作行；49px置顶栏可关闭 |
| 抽屉与弹层 | 274px固定抽屉、黑色127透明度遮罩、阴影/滑入；窗口客户区内嵌套弹层、焦点/Escape/点击外部关闭；修复销毁时访问死窗口导致的崩溃 |
| 资料与联系人 | 原生资料封面、媒体/成员行、不同peer类型、搜索和分页；编辑姓名/照片/备注、添加联系人和真正可解码的二维码 |
| 设置 | 带图标40px/无图标38px原生设置行，通知、隐私、设备、数据存储、高级、语言和本地聊天文件夹；正常账号不再把保存元数据冒充隐私或密码保护 |
| 代理 | 验证地址/端口/MTProto密钥、正确保存HTTP类型、生成有效分享链接；只修改代理字段，保留后端其他设置 |
| 登录前端 | 欢迎/QR/电话/代码/密码状态、231国家搜索和区号、输入校验、正确返回；普通账号继续真实自定义账号密码登录 |
| 语音与通话 | 录音取消/发送、原生语音气泡、播放/暂停/波形定位、等待异步时长再跳转；独立通话窗口及明确媒体不可用状态 |
| 通知与文件夹 | 320×80通知、显示姓名/正文隐私选项、点击进入/回复/已读；账号与服务隔离的文件夹包含/排除/未读/归档筛选 |
| 预览 | app_desktop_preview.exe 或 preview-ui.cmd，一键打开明确标注的离线样例；独立设置、内存数据、不接触正常账号缓存 |

## 验证与证据

- Windows Debug编译：app_desktop、app_desktop_preview、Store测试目标通过。Qt6.11/MSVC；QtSvg，音频模块可选。
- real-product-path：Store23/23；实际自定义TCP测试后端UI工作流7/7，含延迟回复、关闭/切换时的旧回调、媒体0/30/60分页、建群与账号切换。
- mock-only actual Qt：明暗主题的预览交互与登录交互通过，涉及真实产品控件和控制器，不是图片拼接。预览音频用无声WAV和计时器，不构造音频设备。
- source-only：22个定向桌面校验脚本，主题6/6，视觉门禁自身回归，244/244资源哈希。源码校验不等于真实设备验收。
- 35个原生状态/主题，共70张截图；完整覆盖34张参考图的映射。26个PNG状态已建立可检查的逻辑几何，9个JPEG状态缩放系推断，精确对齐仍UNVERIFIED。
- 源码/二进制/映射/图片SHA及隔离设置写入capture-manifest.json；额外交互截图写入interaction-manifest.json。没有提升可信基线、没有放宽严格阈值。
- 原图严格像素门禁：**FAIL**。整图差值包含不同头像、文本、时间与二维码，不能解释为“还原百分比”。有状态映射和尺寸通过也不代表像素通过。
- 实际Windows窗口在实现期间检查过聊天、表情、资料、抽屉和设置；最后一轮Computer Use运行时返回foreground window did not report a process id，最终显示器/DPR检查未完成。

证据目录：artifacts/desktop-ui5-light、artifacts/desktop-ui5-dark，以及artifacts/desktop-ui5-preview*。明细见desktop-ui-trace.md、desktop-reference-map.json和desktop-ui-preview.md。

## 保留的问题与下一步

| 范围 | 当前边界 |
|---|---|
| 像素对齐 | 严格门禁未通过；需同数据fixture或明确定义的静态组件ROI继续逐页修正。9个JPEG参考图还需可靠DPI/缩放证据 |
| 官方兼容 | ChatBackend/provider边界已经存在，官方TDLib/MTProto适配器尚未实现；官方登录QR/SMS/2FA不能真实使用 |
| 隐私与安全 | 项目后端保存部分隐私元数据但不执行访问限制；正常账号选择显示Unavailable。真正密码锁、2FA、安全会话恢复需要实现，禁用保存避免误导 |
| 深层媒体 | 真实麦克风录音、解码/扬声器、通知声音、通话媒体和视频播放尚未设备验证；贴纸/GIF在线资源无provider |
| 产品服务 | 语言包、自动更新、导出归档和第三方钱包等没有对应能力；界面明确禁用或提示不可用，不能假成功 |
| 生产频道 | 本地预览能展示独立频道类型；自定义服务端广播权限/订阅/发言模型仍待实现 |
| 跨平台 | 本轮主要证据为Windows Debug和Qt offscreen；Linux/macOS、真实多DPR和移动设备尚无完整验收 |

前四轮的后端隔离/生命周期修复仍保留；历史25状态证据位于artifacts/desktop-parity-current和desktop-parity-dark，本轮35状态证据优先。用户的整体“一比一”目标保持进行中，不能用上述功能通过替代视觉验收。

最终构建SHA256：0030dc84dc0ad4f6d95e128204b4b90785125b15b02146132390b9191cd789c0，6个截图/交互manifest均与之匹配。最新严格报告：26个状态比较且26失败，9个UNVERIFIED；见[reference-parity-report.json](../../artifacts/desktop-ui5-light/reference-parity-report.json)。TASK-5记录partial checkpoint，整体目标未finalize。最终预览窗口已在Windows窗口列表出现，标题UI Preview — local sample data；前台截图工具错误仍未恢复。

Pass267/F728 in progress: native date/time/calendar/schedule controls replace generic scheduling inputs. Runtime validation pending. Source trace in desktop-ui-trace.md; no overall alignment or real delivery acceptance claimed.

Pass267 validated partial checkpoint: native scheduling/reminder/date/time/calendar/month-year controls and original12 masks; final Release 1eab5c559a97f41826d7599c6a5db86e11e4e39ffbb559ae99a7d9aff8a35835. Full light/dark,35-state1x/Windows2x captures,focused Windows menus/notifications,TCP7/7 and36 staged-export groups pass;653 source/resource hashes coherent across7 manifests. First full attempt caught notification focus-timing assertion; test now waits queued focus and final rerun passes. Strict26failed/9unverified remains. Next native New poll editor and scheduled-message view/state; repeat/online/real-delivery/backend authorization unverified. Preview PID48584 left open.

Pass268/F729 validated partial UI: actual Create poll header entry opens native364px New poll editor with source badges/switches/locks,source field/media/smile placement,12-option default,drag ordering,empty-tail collapse,directional Tab/Backspace,quiz and deadline controls,source solid scroll/timer menu. Final Release ee3dd18163b9318f13392f73c80cce5032ba50e9fe3dc53f7622b6ae09f8f95e;full light/dark,35GUI1x/Windows2x,focused Windows menus/notifications,dark2,TCP7/7 and37 staged-export groups pass;667 inputs/7 manifests coherent. Strict26failed9unverified persists. Poll create/media unavailable instead of silently dropping fields. Solution media/warnings/formatting,poll previews,typed capabilities and remaining header actions still open. Verified copy preview59012 is left open separately from build output.


Final269 Release 777bc15efc1220115db97955180ed6a71de19e000e8be768d69a7ade8f46fef6:624assets/16support,38/38 staged-export source/resource groups;679 compiled/resource inputs coherent across9 manifests (GUI677),working/index/export exact. Focused light29.961s/dark17.653s;GUI35 offscreen1x21.968s/Windows2x38.316s;full light96.730s/dark102.915s;dark2 Calls24.484s;photo light5.167s/dark2 7.928s;Windows Calls25.888s/notifications13.758s;TCP7/7 6.445s. Raw light/dark photo/file preview,embedded menus,explanation warning and rectangular editor PNGs manually inspected. Native logical dimensions pass;strict26failed9unverified remains. Source/resources/runners frozen during final build/capture. No reference thresholds,crops or data changed. Original FormatSizeText always includes one decimal and truncates; matched using overflow-safe quotient/remainder and edge cases. Source menu outer10px shadow/content6px padding corrected after target inspection. These source-reading/inspection corrections are execution learning under existing rules,not a skill-rule gap. Same root implemented/validated/reviewed;no separate agent ran checks. Preview268 PID59012 stays open;mobile2 original hashes retained/excluded. Actual OS chooser,uploads,video decode,stickers,rich entities,typed poll submission and original component pixels remain unverified. Next F731: scheduled-message view/filter and failed scheduled draft recovery,then remaining typed header action dialogs/permissions. Overall TASK-5 remains open.


Final270 Release 41dfd896aff69a389bd9c309879667e5e397353beb65aa5d6c89377b11bbeb85:636assets/16support;39/39 staged-export source/resource groups;691 compiled/resource inputs coherent across9 manifests (GUI689),working/index/export exact. calls-light:23.112s;calls-dark:33.482s;dpr1:22.379s;windows-dpr2:44.936s;full-light:104.411s;full-dark:103.534s;calls-dark2:27.934s;photo-light:5.023s;photo-dark2:8.171s;Windows Calls31.419s/notifications16.705s;TCP7/7 5.892s;rebuilt app_desktop_store_test24/24 PASS. Raw light/dark/Windows scheduled history,reminders,empty/failure and reschedule target PNGs inspected. Dimensions pass;strict26failed9unverified remains. Final sources/resources/runners frozen during final build/capture;first Release was superseded by store-only read-target correction/relink before final QA. New read/action target excludes local pending+failed IDs while preserving mixed sync cursor,covered by store unit counterexamples. This correction and earlier async-ack fixture/source back/menu/date adjustments are execution learning under existing review/source rules,not skill-rule gaps. Store/test correction used guarded-apply;initial multiline/binary import fallback remains wrapper-compliance residual. Same root implemented/validated/reviewed;no separate agent ran checks. Preview26859012 remains open;mobile2 original hashes excluded/preserved. Remote scheduled pagination/delivery/send-now/reschedule/media,bulk selection,scheduled edit completion after switching panes,typed header permissions and original component pixels remain open. Next F732: scheduled selection frontend and edit completion/draft isolation across pane changes,then remaining typed header menus/dialogs. Overall TASK-5 remains active,not finalized.


Final271 focused state repair: Release ee20220872538dd780864d0f34fa4f5dcd1cfa2efaa9dc158bb55ac6618d3bba;636assets/16support unchanged. Source-only39/39 fresh staged-export groups PASS;691 compiled/resource inputs match working/index/export across3 interaction manifests. Fixture-only Calls light22.195s/dark2 28.031s,full light95.477s,native Windows Calls32.982s,TCP7/7 5.847s PASS. Raw restored-queue-draft target inspected;an earlier deliberately unavailable voice-action toast persists in this combined fixture capture,so it is behavioral evidence only. No new visual geometry/assets changed;35GUI/strict26failed9unverified and store24/24 remain prior270 evidence,not rerun or newly accepted here. Formal backend/original pixels remain unverified. Product sources/runtime capture runners frozen for final build/captures;static source assertion updated afterward under revision37 explicit-file scope,then39 export checks and exact source proof repeated. Plan revision change only registered scripts/validate_desktop_message_interactions.py;compiled product bytes unchanged by that plan change. All271 product/check patches used guarded-apply;historical task wrapper residual remains disclosed. Main edits carried forward from r36 preedit/guarded-apply IDs20261119003029/20261119003729;script guard r37-20261119005554. Same root implemented/validated/reviewed;no separate agent ran checks. Preview26859012 remains open;mobile2 original hashes unchanged/excluded. Next F733: native scheduled-message selection circles,selection header and contextual actions,then remaining typed header action dialogs/permissions. Overall TASK-5 remains open.

Inactive workflow-improvement proposal: a legacy scripts/ Files entry did not authorize a specific child path for guarded-apply,requiring explicit-file registration and r37 READY refresh;Planner evidence also rejected the negative phrase no subagent ran because its role-word check matches ran. These tool/plan usability observations warrant dedicated reproduction and clearer help/negative-evidence handling before any rule change;no installed skill changed. Ordinary CLI wording/role-evidence mistakes remain execution errors,not justification to bypass gates.


Final272 Release ece761a3291399ff88124bb6d60241b35d908e724d726c45636f02cdd4b52d42:636assets/16support unchanged;39/39 staged-export source/resource checks;691 compiled/resource inputs coherent across9 manifests (GUI689),working/index/export exact. calls-light:24.917s;calls-dark:24.398s;dpr1:22.416s;windows-dpr2:38.812s;full-light:95.823s;full-dark:100.394s;calls-dark2:33.713s;photo-light:4.695s;photo-dark2:7.213s;native Windows Calls31.913s/notifications12.790s;TCP7/7 6.442s. Diagnostic GUI35/Windows/full light also passed before Release. Inspected raw light/dark/Windows selected circles,selection header,Send/Delete confirmations,post-delete and partial-failure targets. Source150ms OutCirc header uses one clipped54px stage,ordinary/selected layers slide without independent windows;check animation160ms uses original masks/palette. Layout dimensions pass;fresh strict26failed9unverified remains. No source/resources/runtime runners changed during final Release build/capture. All272 product and documentation edits used guarded-apply,current r37 planned-path coverage retained. No formal atomic bulk API claimed:existing delete_message RPCs execute per ID and preserve failed selections;send-now/reschedule are explicit unavailable capability flows. Actor/peer/newer draft/100-limit/Shift/keyboard guards exercised. Same root implemented/validated/reviewed,no separate agent. Native multiselect shared component is present but ordinary-history selection/context surface remains next F734,along with header Report/Wallpaper/Sharing/Export/typed permissions. Original component pixels and real backend/hardware remain unverified;whole UI open.

Independent preview copy artifacts/desktop-preview-pass272/app_desktop.exe has identical Release SHA;Qt runtime deployed with local VS environment and optional system DXC omitted. Package notifications Windows smoke passed15.132s with Qt installation removed from PATH and local plugin paths;other-machine/media hardware and launcher GUI startup behavior unverified. Existing preview268 PID59012 stays open,not replaced or closed. Mobile2 original hashes preserved/excluded. This focused feature needed no new assets:menu/select and checkbox masks were already owned,avoiding duplicate imports.


### Pass273 / F734 native forward recipient and composer draft (REQ-5 TASK-5; validated partial checkpoint)

Confirmed defect: the enabled Forward handler submitted source peer as destination immediately. Pinned TD690d9209 window_peer_menu.cpp ShowForwardMessagesBox stages a draft for normal recipients and directly forwards to an actual self peer; history_view_forward_panel.cpp and history_view_compose_controls.cpp provide the49px field header and original32px historyForwardIcon.

| Trace | Type | Source evidence | Expected behavior / implementation | Verification | Status |
| --- | --- | --- | --- | --- | --- |
| F734-C1 | component | ChooseRecipientBoxController/peerListBox |364px owned recipient chooser, native search/list rows/footer, actual self first and original Saved avatar | Qt diagnostic light screenshot inspected; Release pending | partial |
| F734-C2 | component | FieldHeader/historyForwardIcon |49px forward preview, original32px mask at7/7, sender/body/thumbnail, cancel;3 pinned source DPR masks,639assets/16support | importer/source40groups initial pass; Release pending | partial |
| F734-I1 | interaction | ShowForwardMessagesBox single chosen and ForwardToSelf | normal target stages existing text without RPC; self direct branch uses actual provider peer; Send accepts empty comment; source peer never silently used as destination | actual Qt diagnostic click/search/Cancel/Send and provider provenance checks pass | fixture-only |
| F734-S1 | state | existing per-peer ordinary/scheduled composer state | source+target+unique forward token retained across navigation; unchanged accepted comment removed before retry; newer text/edit and pre-edit snapshots protected; captured provider/user/generation guards | actual Qt diagnostic peer/edit/Cancel/retry/stale chooser cases pass | fixture-only |

Production forward uses existing provider forward_message(source,message,target), with optional comment via existing send_message. These are separate non-atomic requests; a delivered comment is removed only from its matching draft so retry does not repeat it. Server-driven recipient rights, contacts without existing chats, topic routing, multi-recipient selection, forward options/drop-name/drop-caption flags and typed silent/scheduled forwarding remain open; unsupported flags retain the form and never fake success. The strict original baseline remains26failed9unverified. Diagnostic evidence does not accept original pixels or remote delivery. Original mobile2 files and user preview268 PID59012 are preserved.


Final273 F734 checkpoint: Release b49354858bd03254ef904b5f40c558bcdfd09e103bccf625042df9966d016f68;639assets/16support. Source-only40/40 fresh staged-export groups pass;694 compiled/resource inputs in6 final capture manifests exactly match working/index/export. Fixture-only final Calls light35.668s/dark2 54.701s,GUI35 offscreen1x22.458s/Windows2x40.365s,full light129.903s/dark155.928s,native Windows Calls58.307s/notifications15.963s,TCP7/7 5.832s pass. Keyboard regressions include current-recipient Enter rather than first Saved row,Down/current-row hover and first Escape clearing query. Actual forward cases include Cancel/no send before choosing+Send,source/target drafts,empty comment,accepted comment+failed forward retry without duplicates,newer text,newer edit and its pre-edit snapshot,peer switches,actual self forwarding and old-generation chooser rejection. Raw light/dark2/Windows chooser,composer and failure captures inspected. Fresh native layout contracts pass;fresh strict original comparison remains26failed9unverified. Original supplied conversation snapshots differ in content/avatars/dates as well as remaining visual differences;strict metrics have not been reclassified as acceptance or relaxed.

The first actual draft roundtrip exposed current-peer-only target pruning;fixed cross-peer forward snapshots. Manual image inspection caught an unstyled Cancel footer and initials used for Saved Messages;both now reuse native components. A final keyboard review caught first-row-only Enter routing;fixed before this checkpoint and repeated final captures. Forward callbacks preserve current and stored pre-edit drafts,do not apply snapshots to unrelated newer edits,and bind source/destination/provider/user/generation/token. Comments and forwarding are separate existing backend requests,not an atomic endpoint. Unsupported silent/scheduled flags preserve form;multi-recipient,forward options,contacts without chats,topic routing and formal rights remain open. Product sources/resources/runtime runners were frozen during each build/final capture;docs updated afterward. Source text used guarded-apply;native3DPR bytes/manifest came from the scoped pinned importer. Same root implemented/checked/reviewed;no separate agent ran checks. User preview268 PID59012 remains open/responding;mobile2 original hashes unchanged/excluded. Existing Store24/24 remains prior270 evidence and was not repeated for this frontend-only slice. No new interactive package was launched or installed. TASK-5 stays active;next native Report/remaining header dialogs and ordinary message menus/selection,with forwarding followups retained.


### Pass274 / F735 native Report options and comment pages (REQ-5 TASK-5; validated partial checkpoint)

| Trace | Type | Source evidence | Expected UI / implementation | Verification | Status |
| --- | --- | --- | --- | --- | --- |
| F735-C1 | component | TD690d9209 ShowReportMessageBox/AddReportOptionButton; lib_ui2485 layers/widgets styles |364px owned box,title48px,wrapped14px rows with22/7/8/7 padding,original16px settingsPremiumArrow,windowFg labels,native footer/ripple/release keyboard | actual Qt diagnostic chooser inspected;final Release pending | partial |
| F735-C2 | component | AddReportDetailsIconButton/Settings::CreateLottieIcon | original blocked_peers_empty.tgs,all180frames at120px and1x/2x/3x;source limited-FPS playback once;one active-DPR atlas cache | pinned renderer/import proof and Qt diagnostic animation/frame bounds pass | fixture-only/source-only |
| F735-I1 | interaction | Header report and profile Report entry,original nested GenericBox flow | both enter same native reason/comment pages;Back restores options,Close/Escape cancel;actual existing report_conversation provider request only on submit | actual Qt diagnostic options/Back/accepted payload/4000ms thanks pass | fixture-only |
| F735-S1 | state | newGroupDescription/InputField::setMaxLength/ShouldSubmit/default SubmitSettings::Enter | shared native multi-line field,512UTF16 hard limit,default Enter regardless chat setting,Shift newline,optional/required presentations;24px field sides,22/8/22/16 help divider | actual Qt diagnostic512/newline/required/failure preservation;final captures pending | fixture-only |
| F735-S2 | state | existing provider actor scope and owned modal stack | captured provider/user/generation/peer/pages before asynchronous work;ignore hidden/stale completion,keep error input,avoid silent omission of message IDs | actual diagnostic early stale peer/session/error/unsupported-ID cases pass;new Back/late-generation cases pending final Release | partial |

Current custom account API supplies no opaque report-option pages or message-ID request. Its existing six legacy reason strings and optional conversation comment are preserved;the UI uses original modern components and appropriate original conversation-help text. Required-comment mode is a frontend-only fixture until typed metadata exists. Selected message IDs retain the form with explicit unavailable feedback;they are never discarded into a whole-chat report. Official server-driven nested choices,MESSAGE_ID_REQUIRED routing,rights/creator metadata and actual remote moderation remain open. Preview request trace is local-only and returns no data for production providers. Assets now646/19support,including7 Report resources and3 tool/provenance support files. No original pixel acceptance is inferred. Strict original26failed9unverified remains unchanged.

All274 product/native importer changes before revision40 were covered by revision39 pre-edit/guarded-apply scopes;resource bytes and metadata came from the pinned scoped generator. Revision40 explicitly adds the two existing source-check files,whose old assertions matched obsolete Report dialog variable names/whitespace. Their new assertions follow both UI entries,native comment controller/provider call and account guards;actual Qt request-trace checks remain primary. Current revision40 full planned-path pre-edit coverage renewed20261119041205. No source-check failure was ignored or converted into a pass. Product sources/resources/runners frozen for final build/captures. User preview26859012 and original mobile2 edits preserved;no separate agent work.


Final274 F735 checkpoint: Release644b177fc68529aa841205446e1801f24375261df78a7f9c0b413cfb7dee11f8;646assets/19support. Source-only41/41 fresh staged-export groups PASS,including exact working/index/export hashes of the41 checked scripts.704 compiled/resource inputs in6 final manifests match working/index/export exactly. Fixture-only Calls light40.352s/dark2 46.919s,GUI35 offscreen1x28.868s/Windows2x48.492s,full light133.782s/dark143.630s,Windows Calls61.503s/notifications18.709s,TCP7/7 6.353s PASS. Actual Report cases include both existing entry routes,native options/comment,512 hard limit,Shift newline,default Enter with chat send-on-enter off,Back/no-early-submit,required presentation/red error recovery,exact accepted reason/comment,4000ms success,failure input retention,unsupported selected IDs,stale peer/session,submitted-before-Back and late generation changes. Raw final light/dark2/Windows option/comment/required/error targets inspected. Source reason-label foreground corrected from settings text to original defaultFlatLabel.windowFg,which also tints the original arrow. Fresh native layout contracts pass;fresh strict original26failed9unverified remains unchanged. Current custom API retains its six legacy reason values and optional whole-conversation comment;official opaque option pages/message-ID selection/rights and real moderation remain unverified. No typed field is silently discarded or treated as remote success.

Reporter uses existing owned modal stack,SettingsRow ripple/release keyboard,shared native multi-line description editor and native help divider. Native InputField source confirms512 UTF16 units and default Enter;Report opts into that behavior without changing existing contact/channel submit preferences. Required-mode errors repaint on correction;mode setters reset their own label/limit/submit state. Preview request trace is local-only and thread-safe,with accepted/error attempts distinguished;normal provider contracts unchanged. Existing Report source assertions were updated under revision40 explicit-file scope instead of keeping obsolete modal variable/whitespace spellings. Text patches guarded;native resource/manifest bytes generated within pinned importer scope. All product sources/resources/runtime runners frozen for final build/captures;docs afterward. Current40 planned-path coverage renewed041205;pre40 source/resource scope evidence retained in history. Same root implementation/check/review;no separate agent ran checks. No installed-skill rules changed. Preview268 PID59012 still open/responding and mobile2 original hashes unchanged/excluded. Store24/24 remains prior270 evidence,not repeated for this frontend-only change. No new interactive package launched. TASK-5 remains active;next F736 ordinary message context/menu/selection,followed by remaining header pages,Forward multi-recipient/options and capability-dependent UI.


### Pass275: source-default Report width and confirmation geometry correction (REQ-5 TASK-5; partial)

Pinned lib_ui GenericBox::width() falls back to boxWidth320, while boxWideWidth is364. TD ShowReportMessageBox never overrides width: both options and comment pages now use320, including queued resizing and wrapped option size hints. Pass274 claims of364px native Report width were incorrect and are superseded here; their historical evidence is retained. Poll, date/time and recipient list keep explicitly requested364px widths.

TD ui/boxes/confirm_box.cpp uses boxPadding24/14/24/8 without title and zero text-top padding below a48px title. Shared confirmation paragraphs now opt into the source default font-metric line height and boxTextFg; unrelated rich paragraphs keep explicit line heights. Existing geometry fixtures were corrected from the old22px top/line and8px title gap to source defaults. This is a source-backed correction, not a relaxed screenshot threshold.

Final Release6c6979ce7c319cbf7782ae321d3bf2c36f83fce665d90141bc3aef07ae2d7ca0: fixture-only Calls light38.344s/dark2 50.713s;GUI35 offscreen1x28.159s/Windows2x41.322s;full light131.067s/dark120.197s;direct Windows Calls65.210s/notifications19.256s;localhost TCP7/7 in6.444s. Source-only41/41 fresh staged-export groups and41 script hashes match;704 compiled/resource inputs in6 final manifests exactly match working/index/export.646assets/19support unchanged. Layout contracts pass;strict original26failed9unverified remains. Raw light/dark Report and ordinary/titled confirmation captures inspected. First intermediate run exposed stale fixture expectations;the known-obsolete full run was deliberately interrupted and preserved under pass275-attempt1,then all suites reran on frozen final inputs.

Same-agent implementation/check/review by root;no separate agent ran checks. Smaller alternative of fixing only Report width would leave confirmed shared padding/foreground/line errors. Original constructor defaults must be checked before interpreting inherited style names;green functional checks do not establish visual parity. No installed skill rules changed. Preview268 PID59012 remains open;mobile2 original hashes preserved/excluded;no push or new interactive launch. Store24/24 is prior270 only. TASK-5 continues with F736 ordinary message menus/selection,remaining header pages and Forward options;actual remote/official rights/hardware/original pixels remain unverified.


### Pass276 / F736 ordinary message context actions (REQ-5 TASK-5; partial)

Extracted the actual message-context controller and applied pinned history_view_context_menu.cpp ordering for the supported subset: Reply,owned Edit,conditional Pin/Unpin,media actions,Copy Text,Forward,owned Delete. All primary actions use original24px menu masks. Save As... uses original menu/save_image or menu/download at1x/2x/3x;Copy Image fetches and decodes full attachment bytes. Removed diagnostic Copy Attachment ID and the duplicate simultaneous Pin/Unpin entries. Internal legacy controls remain outside the product menu. Current custom provider permits only own-message deletion;official local-only/incoming/admin permissions are not inferred. Native Select/bulk header,full reaction strip,pin/delete dialogs,media loading/copy restrictions and broader native capability branches remain open;the retained quick-reaction submenu is explicitly not accepted as native reaction-strip parity.

Every menu callback captures provider,user,generation,peer and message and rejects a stale/deleted target. Reply/Edit/Forward/Pin/Delete no longer retarget through mutable diagnostic fields. Reactions carry explicit target/token and actor context. Pin completions additionally reject stale user/generation. Save As captures actor before the nested OS picker and checks again before dispatch/write;QSaveFile preserves an existing destination if writing/commit fails. Saving no longer automatically opens a separate image-preview window. OS picker behavior itself remains unverified;forced temporary destinations exercise actual fetching/atomic writing. Clipboard copy uses a scoped change listener,latest-request sequence and native Windows clipboard sequence;it neither overwrites a newer text copy nor lets an older image request win. All MIME formats are backed up/restored by this new fixture.

The first Release attempt lacked the new fixture QBuffer include;fixed before runtime acceptance. Initial offscreen suites passed but direct Windows caught a real late-image/new-text clipboard overwrite. That failed run is preserved under pass276-attempt1;native sequence protection and completion-based waiting repaired it. Menu screenshots initially captured only the host window;changed to QMenu::grab so final light/dark2/Windows evidence contains the menu itself. Raw final menu images inspected. An unrelated photo-with-caption double-timestamp defect was found in the earlier host capture and retained as the next feasible correction;it is not marked resolved here.

Final Release4cdf4b5d4d5b53901f52ee45d0d7157320730a6935ed4f698f10078f8e1fe4e5: fixture-only direct Windows Calls62.915s/notifications19.400s;Calls light40.147s/dark2 46.386s;GUI35 offscreen1x24.126s/Windows2x48.659s;full light120.640s/dark124.270s. Actual menu fixtures cover order/original masks,conditional pin/owned mutation,target retargeting,Copy Text,full Copy Image,new clipboard precedence,Save As byte equality,no extra preview and stale actor/file-write rejection. Localhost TCP7/7 in6.610s. Source-only41/41 fresh staged-export groups and41 script hashes match;710 compiled/resource inputs across6 final manifests exactly match working/index/export.652assets/19support. Layout contracts pass;strict original26failed9unverified unchanged. Store24/24 remains prior270 only;real remote,official provider,hardware and original pixels unverified.

Revision41 adds the existing popup source checker explicitly to scope;it now follows the shared controller/native masks/conditional actions instead of insisting on debug IDs and line_icon spellings. Same-agent implementation/check/review by root only;no separate agent ran checks. Implementation Quality Contract and smaller-alternative check favor reusing the existing native menu/attachment path over a parallel UI. Text patches guarded;native assets generated from pinned scoped importer. No thresholds/references/crops or installed skill rules changed. Runtime inputs frozen for final build/capture. Original mobile2 hashes and open preview268 PID59012 preserved;no new interactive launch or push. TASK-5 remains active for photo metadata,ordinary Select/bulk flow,pin/delete dialogs,remaining header pages and Forward options.


### Pass277 / F737 single photo information path (REQ-5 TASK-5; partial)

The actual media menu host capture exposed an unconditional image timestamp followed by a second ordinary footer. Removed that parallel timestamp painter. Captioned photos use the common ordinary footer once;bare photos use the same time/pin/count/state painter inside the image and no extra outside footer space or caption gap. Source Message::drawInfo and chat.style establish4px image edge delta,8x2 padding,13px date font and a half-height rounded plate. Added original image foreground/background/selected-background colors for all four theme variants with correct #rrggbbaa alpha parsing;Tinted foreground alpha242 is preserved. Existing ordinary footer colors and geometry remain unchanged. Selected image colors have source-only evidence;their full rendered selection appearance remains open.

Actual Qt delegate render regression covers incoming/outgoing captioned/bare photos. A solid-red image probe detects the old unwanted dark timestamp plate inside captioned photos and requires a visible plate on bare photos. All four output images exist and were inspected,including bare sent-state/time inside the plate. These isolated fixtures currently use the control default bubble palette;they establish information placement,not full active-theme or original photo geometry acceptance. Next fixture cleanup should apply bubble_palette_from_theme and assert the explicit render count. Full-bleed image borders,media sizing/aspect/cropping and complete original comparison remain unverified.

Final Release13eeff2b7c28bee258f103e3ae1213bbb7db5f967ab8b91d67afa38239f734ff: fixture-only Windows Calls62.219s/notifications20.085s;Calls light40.761s/dark2 50.532s;GUI35 offscreen1x24.994s/Windows2x45.610s;full light121.269s/dark124.515s. Localhost TCP7/7 in6.668s. Source-only41/41 fresh staged-export groups and41 script hashes match;710 compiled/resource inputs in6 final manifests match working/index/export exactly.652assets/19support unchanged. Layout contracts pass;strict original26failed9unverified unchanged. Store24/24 remains prior270 only;OS chooser,actual remote/official provider,hardware and original pixels remain unverified.

The existing expansion source check initially insisted on removed temporary variable overlayTime. Revision42 explicitly scopes that checker and follows the common image-info path plus actual renderer regression instead. It is not a compiled/runtime capture input (confirmed against the manifest),so updating this source-only checker during QA did not change frozen runtime inputs. Product patch was guarded under revision41;all planned scopes renewed under42 before the checker edit. Same-agent implementation/check/review by root;no separate agent ran checks. Smaller alternative of only hiding the caption overlay would leave the bare-photo duplicate outside footer and lose shared delivery/pin/count behavior. No thresholds/crops/references or installed skill rules changed. User preview268 PID59012 and original mobile2 hashes preserved;no new interactive launch or push. TASK-5 continues with native pin/delete dialogs,ordinary selection/bulk flow,remaining header pages and Forward options.


### Pass278 / F738 native pin and unpin confirmation (REQ-5 TASK-5; partial)

Replaced immediate mutable-field pinning with owned320px native confirmation pages. Source pin_messages_box.cpp and Window::ToggleMessagePinned establish ordinary Pin/Unpin buttons,14px text top,private unchecked Also pin for...,group checked Notify all members,and no such option for Saved Messages/broadcast channels. ConfirmBox label bottom8 plus following row top8 gives the16px text/checkbox gap. Source22px checkbox is composed with a238px wrapped box-font paragraph at34/1 and a full accessible label;long names and literal angle/ampersand content remain readable. The existing common confirmation/owned modal host is reused.

Cancel sends no request and preserves the composer. Submit captures provider,user,generation,peer,message and expected pin state,then rejects stale/deleted/replaced context. Current global private pin (Also pin checked),Saved pin and unpin use the existing actual provider request;error retains checkbox/button retry state. Acknowledgements update only the same actor and accept only their own current page. Private one-sided and group notification/silent flags are not in the current API:their form stays open with explicit unavailable feedback instead of dropping a selected flag. This intentionally leaves group pin submission dependent on a typed option contract. Official canPin/creator permissions,short-name metadata,the old-pin variant,other remote outcomes and full original pixel comparison remain unverified. Display-title fallback does not pretend to be official firstName metadata.

Actual Qt fixtures cover private/group/Saved/channel presentations,16px gap/defaults,Cancel/draft retention,global pin/unpin,unsupported one-sided and both group checkbox states,stale generation,error retry and wrapped escaped names. Raw final light/dark2/Windows pin/unpin/error pages inspected. Photo rendering fixtures now use bubble_palette_from_theme and explicitly require both captioned/bare renders in each direction,four total;this resolves Pass277 default-palette/count limitations without claiming full photo geometry parity.

Final Releasecb64ed5005606328e6013895a913c292aa1b85bf6ecd8a7ca8babe1fcd05e185: fixture-only Windows Calls66.491s/notifications25.407s;Calls light43.209s/dark2 57.035s;GUI35 offscreen1x23.888s/Windows2x44.466s;full light122.524s/dark121.380s. Localhost TCP7/7 in7.047s. Source-only41/41 fresh staged-export groups and41 script hashes match;710 compiled/resource inputs in6 final manifests match working/index/export exactly.652assets/19support unchanged. Layout contracts pass;strict original26failed9unverified unchanged. Store24/24 remains prior270 only.

Execution correction:an initial QA launch began before the build session exited,locking the old executable and causing LNK1104. Those old13eeff runs are preserved under pass278-premature-build and explicitly excluded. Tests exited normally;then linking completed and all final suites ran on cb64ed. The QA artifact now checks all source/resource timestamps before any direct Windows test,and build-to-QA is chained only after successful build exit. No production process was closed. Same-agent implementation/check/review by root;no separate agent ran checks. Smaller alternative of reusing the existing confirmation and checkbox masks was chosen over a separate popup system. Product/runners/resources frozen for final captures;no reference/crop/threshold or installed skill changes. User preview268 PID59012/mobile2 hashes preserved;no new interactive launch or push. TASK-5 continues with native Delete/Remember flow and hiding deleted rows,ordinary selection/bulk/header/Forward/reaction gaps.

### Pass279 / F739 native Delete and persistent deletion visibility (REQ-5 TASK-5; partial)

Native single-message Delete now uses the 320px confirmation, blue Delete action, source private/group wording, remembered revoke default, 20px first checkbox gap and a 150ms Remember this choice slide with 10px gap. Unsupported local-only deletion retains the form and reports unavailable without making a global request or persisting the preference. Global deletion captures actor, peer and immutable target; stale results and errors cannot close another dialog. Exact original expanded-height pixels, full capability metadata and bulk deletion remain open.

Deleted messages are hidden in ordinary/scheduled models, search and sidebar snippets; unread anchors advance to a live incoming row. An actor-scoped deletion-ID registry preserves deletion through stale full/incremental/history/late-ACK/cache data without creating absent conversations. Optional sorted cache metadata retains unloaded tombstones. Preview instance nonces prevent reused generated IDs. Clipboard fixture backup now preserves typed MIME data. These are same-agent changes and reviews by root only; no separate agent ran checks.

Final Release f23df0377065c7caae39333685c9faf554bdbb75e824fc287082ddb9b80959d5: fixture-only GUI35 offscreen1x and Windows2x, full light/dark, Calls light/dark2 and Windows Calls/notifications passed. Fresh store25/25 and localhost TCP7/7 passed. Source-only41/41 staged-export groups pass;710 source/resource inputs across6 manifests match working/index/export.652 assets/19 support unchanged. Layout contracts pass; strict original26failed9unverified remains partial. Light/dark Delete screenshots were inspected. Remote/official provider, hardware and complete original pixel parity remain unverified.

Failed attempts remain under pass279-attempt1/2 and attempt3-windows-dpr2. The first two exposed fixture refresh/scene-reset errors and were corrected. The third was a window-size mismatch; the identical binary passed a standalone retry without source, threshold or viewport changes. Its cause remains unverified. User preview268 PID59012 remains open; mobile2 edits preserved; no push. Next: remove opaque-ID numeric guesses from read-receipt display, then continue ordinary selection and unfinished header actions. Reusing native confirmation and a shared store ordering helper is preferable to parallel popup or ID parsers. REQ-5 TASK-5 remain active.

### Pass280-281 / F740-F741 opaque receipts and header notification sound (REQ-5 TASK-5; partial)

Read receipts now share loaded-history ordering instead of numeric ID suffixes. Unloaded markers cannot prove relative progress; own markers and pending/failed/scheduled/deleted targets cannot invent read state. Removed the unused parallel helper and duplicated mobile tick parser. Fresh store26/26 covers suffix collisions, nonnumeric IDs, huge unknown suffixes, shared transcript/tick results and local states. This conservatively leaves unloaded official read ranges unknown until typed provider metadata exists.

Header Mute notifications now enables Select tone and Disable/Enable sound. It reuses the source-derived364px tone page and persists local sound overrides per account scope, user and peer, with category fallback. The actual desktop notification sound decision consumes the same override. Cancel retains preferences; Save rejects stale provider/generation/peer before any sound or preview-volume write. Native custom ringtone upload/audio playback/volume remain unverified or unavailable; these local preferences do not claim remote synchronization. Actual menu/tone handlers cover effective default, toggle, Cancel, Save, other-peer isolation and stale generation/peer.

Final Release dca315af29792dbe194cf3a2753b9b45fae106cfbfc19310cdc8567fb8ef69ab: fixture-only full light132.396s/dark2 173.277s;GUI35 Windows2x46.484s/offscreen1x25.004s;notifications14.931s;real-product-path localhost TCP7/7 in6.617s. Source-only41/41 staged-export groups and41 script hashes match;710 compiled/resource inputs across5 manifests match working/index/export. Layout pass;strict originals26failed9unverified. Native tone screenshot inspected;hardware and official/remote provider remain unverified.652 assets/19support unchanged.

First Windows attempt failed its wall-clock-sampled intermediate checkbox frame and is preserved in pass281-attempt1-gui-windows2;identical binary retry passed. Failure cause is not proven. Inspection found the fixture only waits for time>=50ms, which may include the completed120ms state;next slice will exercise a fixed intermediate animation time without changing production duration or image thresholds. An initial QWidget/QDialog signal signature compile error was corrected before final build;no old binary QA accepted. Same-agent implementation,checks and review by root only;no separate agent ran checks. Obvious smaller alternative: reuse tone UI and one receipt helper;no duplicate popup or ID parser. Preview268 PID59012 and mobile2 preserved;no push. Remaining native header pages,ordinary selection/reaction strip/Forward options and original pixel parity keep REQ-5 TASK-5 active.

### Pass282 / F742 message Report routing and animation fixture (REQ-5 TASK-5; partial)

Added native Report after Delete for regular incoming bot/channel/supergroup messages, including the megagroup alias. Ordinary user/basic group/outgoing/pending/failed/scheduled messages exclude it. Reuses the original report mask and native320px options/details, capturing the immutable message ID. Actual six-kind fixtures prove conditional presence, original icon, outgoing exclusion, stale-session rejection and unsupported selected-message reporting retaining comments without calling report_conversation. Bot/channel menu light/dark2 screenshots inspected. Album/service-message metadata and server-driven options remain unverified.

The checkbox painter regression now pauses the real120ms animation at60ms, captures its intermediate frame, then resumes and requires natural completion plus distinct off/middle/on images. This removes the lower-bound wall-clock sampling ambiguity found after Pass281;production animation duration/painter and all image thresholds remain unchanged. It does not prove the cause of the earlier Windows failure.

Final Release37fd1eecbb4436b49988c8aa19e50ce6883fe51806fb3cc8856773e0a8862aa9: fixture-only GUI35 Windows2x46.801s/offscreen1x25.464s,full light130.515s/dark2 157.845s,notifications16.1s;real-product-path localhost TCP7/7 in7.088s. Source-only41/41 staged-export groups and41 script hashes match;710 inputs across5 manifests match working/index/export. Layout pass;strict originals26failed9unverified.652assets/19support unchanged. Store26/26 is Pass280 evidence on unchanged core,not rerun for this main-only slice. Actual remote/official provider,hardware and complete original pixels remain unverified.

Same-agent implementation/check/review by root only;no separate agent ran checks. Implementation Quality Contract preserves explicit unsupported input and immutable actor/target boundaries. Obvious smaller alternative: reuse existing Report pages and real QVariantAnimation instead of a parallel dialog or weakened screenshot assertion. Preview268 PID59012/mobile2 preserved;no push. Continue native Export chat history frontend,ordinary selection and unfinished header/reaction/Forward pages;REQ-5 TASK-5 remain active.

### Pass283 / F743 native chat export frontend and calendar initial anchor (REQ-5 TASK-5; partial)

Header Export chat history now opens the source-derived364px panel with480px inner content plus48px title. Seven media rows use22/8px padding and Photo-only default. The size slider follows all100 native pseudo-discrete steps from1 to4000MB with8MB default and source label placement. Local UI state retains media mask,size index,format,path and date/time limits. Format uses the native320px three-choice dialog with Cancel/Save. Path text is elided within its320px text area and retains the full path tooltip;the OS folder chooser rechecks actor/peer after returning. Date links use2013-08-01/current-day bounds,Reset and source600-second crossing-range correction. Time uses source ChooseTimeWidget two126px phrase fields in a320x197 dialog,not the distinct clock-with-colon control. Export keeps options and explains unavailable archive capability without fake files or RPC success. Official archive capability,OS folder interaction and original complete panel pixels remain unverified.

Extended the shared native calendar with export320px width,42x38 cells,32px inner circle and38px scroll steps;ordinary364px defaults stay intact. Manual capture review caught a real initial anchor bug: hidden QScrollArea had range0,so the initial setValue was lost while the title already showed the requested month. A standalone probe using the actual compiled widgets demonstrated bar0 and selected targets thousands of pixels below view. The visible-layout callback restores the requested month;all three long/short-range/default/export cases now place the selected day at visible y221/228. Actual Qt regression checks selected-day visibility and native blue highlight,not merely a dateChosen signal. Native scroll overlay reused instead of OS scroll chrome.

Final Release91816225abe299e521be12b76fea7988f8d2fc0cf1b71719058dcba85b92f1e0: fixture-only GUI35 Windows2x43.944s/offscreen1x23.449s,full light131.967s/dark2 151.673s,notifications12.721s;real-product-path localhost TCP7/7 in6.536s. Source-only41/41 staged-export groups and41 script hashes match;710 compiled/resource inputs across5 manifests match working/index/export. Export/time/calendar/format/unsupported pages inspected in raw light/dark captures. Layout pass;strict originals26failed9unverified.652assets/19support unchanged. Store26/26 remains prior280 on unchanged core.

Initial functional passes are preserved under pass283-attempt1 and attempt2;they were not visual acceptance. Attempt1 had content-width and calendar-anchor defects;attempt2 corrected those but still used the wrong time widget and clipped path text. Final captures include source geometry and painted highlight checks. An exploratory Debug full suite timed out at360s and is explicitly not a pass;the unchanged timeout was not broadened and final Release passed. Computer Use import succeeded but list_apps twice failed with native pipe unavailable/os error2;actual desktop click review remains unverified and a nonblocking reconnect question was sent. Qt-native Windows fixtures are separate evidence.

Same-agent implementation/check/review by root only;no separate agent ran checks. Implementation Quality Contract includes Cancel/Save,range/default/boundary,normal-provider unsupported input and stale actor/peer checks. Obvious better alternative:reuse existing native controls,scroll overlay and shared calendar metrics rather than parallel date logic or generic OS widgets. No screenshot thresholds/reference crops changed. User preview268 PID59012 and mobile2 hashes preserved;no push. Continue unfinished header pages,ordinary selection/reactions/Forward options and original UI comparison;REQ-5 TASK-5 remain active.

### Pass284 / F744 preview launcher and deployed runtime (REQ-5 TASK-5; partial)

The WIN32 preview launcher now passes CREATE_NO_WINDOW for the console-subsystem Qt application. Its own PE subsystem is WINDOWS_GUI;the child remains CONSOLE. This removes console creation from this launch path without changing application menus. Launcher target builds;source/PE inspection and deployed Windows GUI smoke pass. This is not a human flicker acceptance claim.

Prepared artifacts/desktop-preview-pass284 with32 deployed runtime files and a SHA256 manifest. App91816225 matches the accepted Pass283 binary exactly;launcher08c9dcaeaded4b29a899cfe7a05bae480f0c80bea34fb428c5d7133aa934beb5. Deployed Windows GUI smoke passed36.055s with external Qt PATH/plugin overrides removed. Initial package smoke lacked the required reference-layout map and failed General capture;second invocation used an invalid theme token. Both artifact-runner failures are preserved and excluded;the corrected invocation uses the existing light/map contract,not changed product geometry. Deployment rerun with Visual Studio environment supplied the runtime dependencies. No main app sources/resources changed and no broad GUI suite was rerun for this isolated launcher change;Pass283 remains the compiled UI evidence.

Launched the immutable package through its native launcher:PID52068 responds and exposes a native main-window handle. Original preview268 PID59012 remains running. Both must stay open for user verification;future builds must not overwrite either deployed folder. Actual mouse review remains unverified because Computer Use list_apps twice reported missing native pipe;reconnect question remains nonblocking. Same-agent implementation/check/review by root only;no separate agent ran checks. Obvious smaller alternative:one creation flag and existing native launcher/deployer,reusing accepted app bytes. No remote/official/hardware or other-machine acceptance claimed;mobile2 preserved;no push. Continue ordinary selection/bulk Forward/Delete and remaining header pages under active REQ-5 TASK-5.

### Pass285 / F745 immutable multi-message Forward drafts (REQ-5 TASK-5; partial)

Forward chooser/controller and composer snapshots now retain an ordered unique list of up to100 immutable IDs. Single-message entry remains a wrapper. Chooser actions recheck actor,peer,visibility and every live source item;ID prefixes no longer establish forwarding eligibility. Multi-message preview uses source author-list/count wording. Album grouping,short-name metadata,multiple recipients and unsupported option flags remain open. Ordinary Select menus/topbar are the next integration slice;this checkpoint does not claim that user entry is wired yet.

The current single-message SDK calls run in order;only acknowledged items leave the captured draft. Partial failures retain unsent IDs and update the primary preview target. A separately acknowledged comment is not resent on retry;newer text or edit drafts survive. Saved Messages keeps source navigation/text and prunes only acknowledged selections when the original selection still matches. Actual Qt/PreviewBackend fixtures exercise ordered deduplication,peer draft restoration,newer input,partial success and retry,newer edit Cancel,Saved partial/all success and stale actor/deleted source. Multi preview/partial raw PNGs inspected. No atomic batch capability,official metadata or remote delivery claim is made.

Final Releasee4553b550d8f3e51b159af42d8d003149770bb83fd1a4b94cdf4d5b282af93ac: fixture-only GUI35 Windows2x38.354s/offscreen1x22.559s,full light116.673s/dark2 149.094s,notifications13.387s;real-product-path localhost TCP7/7 in6.396s. Source-only41/41 staged-export groups and41 script hashes match;710 inputs across5 manifests match working/index/export. Layout pass;strict originals26failed9unverified.652assets/19support unchanged;prior store26 on unchanged core. Actual official/remote provider,hardware and full original pixels remain unverified.

Same-agent implementation/check/review by root only;no separate agent ran checks. Implementation Quality Contract covers immutable lists,draft ownership and partial ACK counterexamples. Obvious better alternative:extend the existing chooser/snapshot path instead of parallel batch UI or unsupported flags. The existing intentional backend-failure fixture now changes the complete private forwarding state,not an inconsistent legacy single-ID alias. Previews284 PID52068 and268 PID59012 remain open;mobile2 preserved;no push. Continue normal message Select/header/bulk Delete and remaining header/reaction/Forward UI under active REQ-5 TASK-5.

### Pass286-294 / native message UI continuation (REQ-5 TASK-5; partial)

The fixed target remains TD690d9209eebef6b2d4efc1778b2a100b9fa6d55f. The user prioritizes feasible UI, then missing custom backend contracts, then selective comparison with newer upstream UI for better usability. No newer upstream version was fetched or promoted in this checkpoint. Normal mode uses the existing custom backend; --ui-preview uses isolated PreviewBackend data with the same Qt frontend. The official-network adapter is still absent. Telegram's server-side source is not published; a custom service and an official-service adapter are separate future work (https://telegram.org/faq#q-can-i-get-telegram-39s-server-side-code).

| ID | Type | Source evidence | Expected behavior | Implementation | Verification | Status |
|---|---|---|---|---|---|---|
| C-746 | component | native history selection header/menu | Regular Select, source header pills, bulk Forward/Delete; acknowledged IDs alone leave selection | main.cpp; bubble_list_view.cpp | actual Qt ordinary-selection fixture | pass within SDK rights |
| C-747 | component | window/main_window.cpp; platform/win/tray_win.cpp; original application artwork | Original taskbar/window/PE/tray icons; theme-aware monochrome contrast | assets/application; main.cpp; client/src/CMakeLists.txt | original bytes + five ICO frames in both executables; prior preview visual handoff | pass within captured/resource scope |
| C-748 | component | history_view_draft_options.cpp; ui/chat/forward_options_box.cpp; menu_icons.style |364px Forward options,40px rows, original masks; preview without timeline dates | main.cpp; native Forward importer | raw Forward options captures and Qt controls | pass; full pixel acceptance open |
| I-748 | interaction | FillForwardOptions dependency and source draft state | Hide Caption also hides name; Show Name restores caption; Cancel retains draft; Change Recipient and Do Not Forward | ComposerSnapshot.forward_options and existing chooser | actual keyboard/Save/Cancel/peer/actor/unsupported-no-dispatch fixtures | pass; option RPC unsupported |
| S-748 | state | immutable forward drafts and ACK ownership | Re-forward uses original author; Saved partial failure retains previous recipient draft/comment and prunes only ACK items | main.cpp; isolated preview_backend.cpp metadata | actual provider results and Qt failure fixture; current contact name + original author ID | pass in isolated preview |
| C-749 | component | reactStripHeight40,Size32,Image26,Skip7,Extend21/49/39; original reactions_bubble masks | Floating reaction capsule and menu body in one popup, supported emoji catalogue and keyboard focus | NativeMessageMenu/NativeMessageReactionStrip | explicit transparent-pixel checks and native32px cell geometry | pass within catalogue; full original animation unverified |
| I-749 | interaction | actual toggle_reaction API | Immutable message/actor target; choose/remove reaction; timeline pill press+release targets same message and token; ordinary double-click remains | bubble_list_view.h/.cpp and main.cpp | real Qt viewport mouse events through PreviewBackend; stale menu actor cases | pass in fixture; remote membership metadata open |
| C-750 | component | Photo::countCurrentSize; CountDesiredMediaSize; minPhotoSize100/maxMediaSize430 | Standalone photo loses text-bubble frame, keeps native rounding and image info; reactions do not shrink it | bubble_list_view.cpp | actual incoming/outgoing640x360 photo renders,430px image bounds, with/without reactions | pass for ordinary standalone photo |
| C-751 | component | history_view_reactions.cpp; reactionInlinePadding5/2/7/2,Size18,Skip3,Between4 | Native emoji+count pills,22px height, wrapping, service background outside image | bubble_list_view.cpp | actual timeline/picture render and hit testing | pass for supported emoji; ownership not inferred |

Release binary SHA256: d760fe9f7f8f4d2d96395ec99cae9a594d5780e0ed556a8d4b1672da5a3fac7b. Serialized fixture-only checks: gui-windows2=0 (41.823s), gui1=0 (22.653s), full-light=0 (125.852s), full-dark2=0 (162.426s), notifications=0 (15.409s), tcp=0 (6.528s). The TCP suite exercises7 localhost custom-provider workflows (real-product-path). Source-only:41/41 staged-export checks; 733 compiled inputs across5 manifests and41 script hashes match working tree/index/export. The two user-owned mobile QML changes remain untouched and unstaged.

Validation history is preserved: initial reaction-strip functional checks passed but image inspection found a solid stylesheet background; the final custom menu painting has explicit alpha assertions. Compile attempts caught Qt meta-object lookup misuse, duplicate double-click override and declaration order; these were repaired without accepting the failed builds. The original-author fixture now checks original ID/current contact name rather than a temporary nickname overwritten by real contact loading. No image thresholds, trusted originals or baselines were relaxed.

Remaining frontend scope: wallpaper/sharing/manage/boost/checklist pages, multi-recipient and advanced Forward flags, caption/forward/reply/group/album photo geometry, reaction ownership/userpics/dynamic catalogue and original animations, and full visual comparison. Unsupported drop-name/drop-caption forwarding currently keeps input and sends no comment or message. The evidence-only desktop-forward-model-probe links the actual Release PreviewBackend object: before-fix it rejected an inserted caption, after-fix it passed captionless forwarding and repeated original attribution. Normal provider interfaces/protocol were not changed. Strict original comparison remains failed;9 modal/JPEG surface alignments remain unverified. Functional/source passing does not establish all-UI or1:1 acceptance.

Same-agent implementation, validation and review by root only; no separate agent ran checks. No push. The overall REQ-5 TASK-5 remains active/partial.

### Pass295-296 / per-chat wallpaper (REQ-5 TASK-5; partial)

| ID | Type | Source evidence | Expected behavior | Implementation | Verification | Status |
|---|---|---|---|---|---|---|
| C-752 | component | background_box.cpp; background_preview_box.cpp; overview.style |364px chooser,108x193 gallery cards,29px overview check;364px square real-message preview without date chips | NativeWallpaperCard and NativePeerColorMessagePreview | raw light/dark PNG inspection and actual Qt geometry/keyboard fixture | pass within local catalogue; full pixels open |
| I-752 | interaction | backgroundCheck/backgroundCheckbox in boxes.style; apply/Cancel |30px service Blur overlay,200ms state animation,real image blur;Cancel does not write;reopen retains Blur | NativeWallpaperBlurCheck and existing bubble renderer | viewport image differs after Blur;original image retained;Apply/Cancel/reopen checks | pass in isolated frontend |
| S-752 | state | account/peer ownership and original per-chat setting | account+user+peer-scoped atomic local image;global wallpaper unchanged;stale generation/peer/account cannot apply | main.cpp wallpaper helpers | actual Qt provider/session/scope fixtures and peer return | pass locally;cloud/sync/for-both unsupported |

Header Set Wallpaper now opens the shared frontend. Default/current-file cards use pinned original overview_photo_check masks at1x/2x/3x. Native manifest670 assets/19 support and all18 importers agree. The file chooser decodes real images and retains the original for changing Blur later. Settings have explicit local-device semantics;no remote wallpaper RPC or fabricated cloud catalogue is supplied. Preview messages use the existing conversation renderer,not a separate mock drawing. The stored image is opaque PNG saved atomically to an account/user/peer-derived path.

Pass295 failed with c0000005 before the chooser:the new fixture loaded conversations before set_account_scope,whose documented implementation clears the store,then dereferenced the missing selection. Failed captures/logs and debugger evidence are preserved. Pass296 sets scope before user/sync,checks selection before dereference and restores the prior store/provider after the fixture. This was a test-initialization defect;the failed build was never deployed. Source-only checks had passed before the runtime failure,so runtime validation remained required. No baseline,tolerance or check was weakened.

Release SHA256 1897a3fbb581206c44d556509bf71c5b98b7fcd6b34548550e62d662470c8b1f. Serialized checks: gui-windows2=37.198s/pass, gui1=22.024s/pass, full-light=120.04s/pass, full-dark2=148.918s/pass, notifications=10.479s/pass, tcp=5.956s/pass. TCP includes7 localhost real-product-path workflows. Other runtime evidence is fixture-only/mock-only actual Qt. Source-only41/41 staged-export groups;736 compiled inputs across5 manifests and41 script hashes match working/index/export.

Strict1x original comparison remains26 failed/9 alignment-unverified. Computer Use still reports native pipe unavailable after the user reconnect message;actual desktop/flicker acceptance is unverified. The accepted immutable preview294 PID66024 remains open. Existing2 mobile QML changes are unchanged and unstaged. Same-agent implementation/check/review by root only;no separate agent ran checks. No push. Remaining feasible pages and caption/forward/reply/group/album photo geometry continue under active partial REQ-5 TASK-5;newer-upstream comparison and backend completion follow UI work as requested.

### Pass297-299 / photo variants and forwarded service text (REQ-5 TASK-5; partial)

| ID | Type | Source evidence | Expected behavior | Implementation | Verification | Status |
|---|---|---|---|---|---|---|
| C-753 | component | Photo::countCurrentSize/countOptimalSize; CountDesiredMediaSize/CountPhotoMediaSize; FrameResizeMayExpand | caption/forward/reply/group photos use max430/min200 body width and native less-crop sizing;full-width media edges;5px caption skip | BubbleDelegate shared measurement/painting | actual Release object162 role-fixture renders;actual main light/dark photo information captures | pass within represented variants;full original pixels open |
| I-753 | interaction | Message::needInfoDisplay/embedReactionsInBubble; reactionButtonParameters | photo-ending bubbles keep reactions on chat background with matching geometry;avatar ends above external reactions | bubbleBody,react painting and reactionRects |162 matrix includes wide/narrow forward/reply/group reactions;pixel gap/background and hit-rectangle containment;existing main viewport dispatch tests | pass for geometry/common dispatch;membership metadata open |
| C-754 | component | drawForwardedInfo/msgServiceFont/msgServiceFg; two-line source elision |13px semibold service-colored Forwarded from;wrap/elide at2 lines,including long source names | common native_text_lines helper and measured service rows | raw long-forward narrow PNGs and full Forward options/controller regression | pass within current source metadata |
| S-753 | state | message bottom-info reserved text width | short caption and timestamp share a line when they fit;image info painted once | shared footer measurement | actual main photo fixture and role matrix;short caption row14px shorter than Pass297 | pass within represented state |

The photo path now measures available width after reserving group avatar space,before applying the430px cap. Caption text measures against the resulting inner width. Image edges reach the bubble sides;caption/header padding remains distinct from media. Minimum200px bubble media width,100px height and source3/4 visible-crop threshold preserve narrow portrait behavior. Non-image cards retain their existing path. Forwarded service text and link previews reuse the same wrapped/elided line helper. Main menus,backend contracts,permissions and composer drafts were not changed.

Pass297 and Pass298 each passed all6 serialized runtime groups plus41/41 staged-export source checks and736 exact compiled inputs. Final Pass299 evidence supersedes those binaries. The standalone evidence probe links the actual Release BubbleDelegate/asset/widget objects with role fixtures;it registers native fonts. Its default palette is component evidence,not an original screenshot match;actual main light/dark captures remain separate. The162 cases cover3 viewport widths x3 image shapes x9 caption/forward/reply/group/long-text/reaction variants x2 directions. It checks image bounds,width,minimum visible height,short-caption row height and all5 reaction hit rectangles/background gaps. It does not simulate backend rights or album metadata.

Validation history:initial matrix wrapper miscounted3x3x6x2 as216;corrected to108 without dropping cases. The added reaction assertions then detected cropped bottoms in the evidence probe:its2px-tall QListView enabled a scrollbar,so sizeHint used the smaller viewport while painting used the outer width. Failed162 captures and their input hashes are preserved under desktop-photo-variants-failed-viewport. The corrected fixture removes the frame/scrollbar and uses matching logical widths;all bounds and pixel assertions remain unchanged. No product test,baseline or tolerance was relaxed.

Final Release SHA256 7b45ec40c60cbcc1d345c201f23f193692d1f90cb1c6f6e234c59bfc57bb26e6. Serialized fixture-only/mock-only Qt checks: gui-windows2=37.262s/pass, gui1=22.795s/pass, full-light=124.375s/pass, full-dark2=150.679s/pass, notifications=11.072s/pass, tcp=6.489s/pass. TCP7/7 exercises real-product-path localhost workflows. Source-only41/41 groups;736 inputs/5 manifests/41 script hashes match working/index/export. Final role matrix162/162 in6.323s;runner/source/object/binary hashes recorded. Native assets remain670/19.

Strict1x original comparison remains26 failed/9 alignment-unverified. Computer Use native pipe still unavailable;actual desktop/flicker acceptance is unverified. Immutable preview294 PID66024 remains open;mobile2 untouched/unstaged;no push. Same-agent implementation/check/review by root only;no separate agent ran checks. Remaining scope includes sharing/manage/boost/checklist pages,album grouping and richer media metadata,advanced forwarding flags/multiple recipients,reaction ownership/catalogue/userpics,wallpaper cloud/for-both/dark-preview toggle and full original comparison. REQ-5 TASK-5 remains active/partial.

### Pass300-305 / native sharing controls (REQ-5 TASK-5; partial)

| ID | Type | Source evidence | Expected behavior | Implementation | Verification | Status |
|---|---|---|---|---|---|---|
| C-755 | component | window_peer_menu.cpp ShowDisableSharingBox; showOrBox; feature_list/infoStars styles |364px info page,120px original stop illustration,2 feature rows,308x42 primary,close and locked states | main.cpp; native Sharing resource importer | actual optimized Release focused/full Qt captures;90 original frames at1x/2x/3x reproduced | pass within represented states;full original pixels open |
| I-755 | interaction | addToggleNoForwards; Enable Sharing request confirmation | Cancel preserves state/draft;own restriction can be removed;peer restriction requires approval;request does not clear protection | actual Qt controllers and PreviewBackend-only simulation | real header/menu/buttons,request title/semibold name,Cancel/Apply/enable/request/stale provider/generation/scope fixtures | pass in isolated preview;remote permission state unsupported |
| S-755 | state | sharing-disabled private peer,No Forwarding/No Saving feature promises | protected preview source hides Copy/Save/Forward,invalidates stale menu and pending copies;forward comment is retained without dispatch | preview_backend.cpp and guarded main.cpp entry/callbacks | selected/header menus,direct copy/save,no-file assertion,provider denial,comment count and actual Release object probe | pass in preview;actual server enforcement unverified |

Original stop.tgs90 frames/60fps and menu/share_on.svg/menu/download_off.svg are preserved from TD690d9209eebef6b2d4efc1778b2a100b9fa6d55f. The pinned rlottie8c69fc20cf2e150db304311f1233a4b55a8892d7 renderer produces120px atlases at1x/2x/3x,grid30x3,with original alpha/color. The renderer/recipe/provenance are build-only support files;the desktop runtime still uses Qt images and existing libraries. Native manifest676 assets/22 support;all existing importers plus new Sharing verification agree.

Sharing state exists only in PreviewBackend and its optional UI metadata. Normal provider interfaces/protocols were not changed and expose an unavailable,visibly disabled action with tooltip/accessibility explanation. The renderer preserves other message actions. Protected forward preflight sends no comment or message and keeps input. Enabling a peer-owned restriction records a pending preview request and retains protection. No remote privacy guarantee or Premium purchase outcome is simulated. Request markup is explicitly trusted static markup with the peer name HTML-escaped;ordinary message-sheet text remains escaped by default.

Header and message menus capture account scope in addition to provider/actor/generation/peer. Pending image copies recheck the captured peer/scope;save callbacks recheck original peer protection and scope before writing. Source-owned selection deletion/reply behavior stays available. No new admin permission is inferred from send permission.

Failure history is retained:Pass300 compile caught a missing inner save callback capture. Pass301 full-light failed the combined Sharing-page visibility/width assertion;the later controller explicitly sizes to natural content and reports364x391. The added focused entry initially dereferenced an uninitialized modal host;ensure_modal_host now runs before fixture cleanup,and optimized focused/full checks support the repair. The adapter probe's original outsider seed used reserved alice,which the established preview constructor remaps to the supplied actor;an independent eve/blake seed now tests the same outsider-denial assertion. All failed artifacts remain excluded from acceptance. Separate /Od diagnostic executables enabled fast single-page diagnosis;only final optimized Release is accepted below. Unsupported-button image inspection found active-looking disabled styling;the final muted style has a real background-pixel assertion in both theme paths.

Process history:the pre-edit gate rejected the exact preview-validator path,but the shell continued and edited it. The new importer was also created under a directory lease without an exact script path in TASK Files. Noncompliance r46-20261119183009 records both lapses. Exact paths were added to the existing user-authorized UI plan;plan/READY/full visible output/lease/pre-edit were refreshed and the historical lapse resolved without claiming retroactive pre-edit compliance. Subsequent affected work is checked from the staged export. Shell gate dependencies now stop on failure. These are execution corrections,not an installed-skill change.

Final optimized Release SHA256 8559bb76e38eaab2425bb2b612498e17fd9e4134936ae362d72a67da197898ed. Serialized runtime groups: gui-windows2=35.879s/pass, gui1=21.517s/pass, full-light=117.746s/pass, full-dark2=148.06s/pass, notifications=9.729s/pass, tcp=5.867s/pass. TCP7/7 is real-product-path localhost validation;other UI suites are fixture-only/mock-only actual Qt. Source-only42/42 staged-export groups;745 compiled inputs across5 main manifests and42 script hashes match working/index/export. Focused Sharing uses the same final binary. The model probe links the actual final Release adapter object and checks private rights,deny/enable,pending approval and instance/actor/group isolation;its source/object/binary hashes are recorded. Raw light/dark/locked/request/unavailable images inspected.

Strict1x original comparison remains26 failed/9 alignment-unverified;no threshold or baseline changed. Computer Use still reports missing native pipe,so actual desktop/flicker review is unverified. Preview294 PID66024 remains open and unchanged;mobile2 preserved and unstaged. Same-agent implementation/check/review by root only;no separate agent ran checks. No push. Remaining feasible management/boost/checklist pages,advanced forwarding,album metadata,reaction ownership/catalogue and full visual comparison continue under active partial REQ-5 TASK-5. Backend completion and selective newer-upstream comparison follow UI work as requested.

### Pass306-308 / creator-only group and channel information (REQ-5 TASK-5; partial)

| ID | Type | Source evidence | Expected behavior | Implementation | Verification | Status |
|---|---|---|---|---|---|---|
| C-756 | component | boxes/peers/edit_peer_info_box.cpp createPhotoAndTitleEdit/createDescriptionEdit; info.style editPeerPhotoMargins/editPeerTitleMargins/editPeerDescription |364px editor,72px photo,128-character name,borderless multiline description,Save/Cancel | main.cpp existing native controls; dedicated peer-description mode preserves other fields | final optimized Release group/channel screenshots,light1x/dark2x; multiline expansion/contraction fixture | represented basic editor passes;full management/source-pixel acceptance open |
| I-756 | interaction | original Manage Group/Channel action and edit controller Save/Cancel | actual overflow entry opens creator editor;Cancel preserves data;Save refreshes title/about without replacing composer | header capability/callback and guarded editor; member/admin read-only browsing | actual header and buttons,empty name,member counts,Save/Cancel,old generation/account scope | pass within isolated preview;production edit capability absent |
| S-756 | state | original canEditInformation/creator checks and title/about limits | creator rights explicit;membership and provider/actor/peer/scope guard;validation atomic | PreviewPeerDetails.can_manage,PreviewBackend creator map and preview_edit_peer helper | actual Release adapter object probe:Unicode/trim,bounds,no-op versions,empty description,instance isolation,leave denial and seeded-ID collision avoidance | pass in preview;server permissions unverified |

This is the basic information/member-view slice,not full group/channel management. Only acknowledged local preview creation records a creator. Existing seed/sync peers never acquire creator rights from names,send permissions or descriptions. The normal backend interface/protocol remains unchanged and optional capability is absent;it cannot invoke preview edits. Name/description mutation stays in the current in-memory preview instance. Member/admin pages show the represented participants and sole known creator;they do not invent additional admin roles or offer unsupported permission mutation. Photo upload/change,permissions,invite links,additional administrators/bans,reactions/history/discussion/topics and other management subpages remain frontend work.

Review found two corrections before acceptance. First,the initial editor reused the channel-creation floating description;the pinned management style has border0,7px top/bottom text margins and32px minimum height. The final dedicated mode uses a plain placeholder and resizes for multiple lines;other note/report/create fields keep their original mode. Second,create_peer's counter could reuse an initial conv_preview_N ID. A collision could associate newly recorded creator metadata with a pre-existing peer. The final generator skips existing IDs,and the actual adapter probe seeds conv_preview_1 and checks that the new chat has a different ID and the existing peer remains unprivileged. No pre-fix runtime reproduction is claimed.

Pass306 full six-group regression passed but contained the description discrepancy and is not final visual acceptance. Pass307 final full regression was deliberately stopped for the seeded-ID repair after Windows2/GUI1 passed. A child started between process inventory and stopping its runner;the first Pass308 link failed with LNK1104 because that test still held the build executable. The remaining test's exact command line/parent were inspected and only those test processes were stopped. Both user previews294/305 remained responding. Pass308 rebuild then exited0. Cancelled/failed artifacts are retained and excluded from final acceptance.

Final optimized Release SHA256 9eb1cf460c5efc5388f254522b06df0b533550435473e1b8649368cf5449b50d. Serialized runtime groups: gui-windows2=35.906s/pass, gui1=21.969s/pass, full-light=118.992s/pass, full-dark2=149.361s/pass, notifications=12.845s/pass, tcp=5.88s/pass. TCP7/7 is real-product-path localhost validation;the UI groups and focused management tests are fixture-only/mock-only actual Qt. Source-only42/42 staged-export groups;745 compiled inputs across5 main manifests and42 script hashes match working/index/export. The actual final Release adapter object probe source/object/executable/binary hashes are recorded in desktop-page-pass308-model-proof.json. Raw final light/dark2 management captures were manually inspected.

Strict1x original comparison remains26 failed/9 alignment-unverified;thresholds/baselines are unchanged. Computer Use after the reconnect reply still reports missing native pipe;actual desktop/flicker review is unverified. Preview294 PID66024 and preview305 PID22516 remain open;mobile2 hashes preserved and unstaged. Same-agent implementation/check/review by root only;no separate agent ran checks. No push. Remaining feasible management/Boost/Checklist pages,advanced forwarding,album metadata,reaction ownership/catalogue,wallpaper extras and full visual comparison continue under active partial REQ-5 TASK-5. Backend completion and selective newer-upstream comparison follow frontend work.

Workflow learning:inspect focused screenshots before starting the full suite,so an obvious source-style mismatch does not force an avoidable complete repeat. The serialized build/test freeze remains necessary;when stopping a test runner,refresh its child inventory before rebuilding. These are execution improvements within the existing workflow,no installed skill was changed.

### Pass309-313 / native group permissions (REQ-5 TASK-5; partial)

| ID | Type | Source evidence | Expected behavior | Implementation | Verification | Status |
|---|---|---|---|---|---|---|
| C-757 | component | edit_peer_permissions_box.cpp NestedRestrictionLabelsList/AddInnerToggle/AddSlowmodeSlider; boxes.style rightsButton/rightsToggle/slowmodeLabel |364px page,36px outer rows,9 nested media types,70px independent aggregate control,inline count/arrow,15px slow-mode thumb | main.cpp native rows/checks/slide wrapper,media row and discrete scaling-slider instance | final Release light1x/dark2x raw PNGs and actual Qt focused/full fixtures | represented classic-group permission states pass;full original pixels open |
| I-757 | interaction | original EditFlags dependencies and Save/Cancel | text/link coupling,media expand independent of aggregate toggle,all on/off,seven slow-mode intervals,Cancel/no-op/Save/reopen | group Permissions entry and guarded draft sheet | Qt mouse/key events,media visibility,aggregate transitions,slow-mode descriptions,Cancel/Save/reopen and stale-generation rejection | pass in isolated preview;remote enforcement unverified |
| S-757 | state | creator-only default restriction editing;EmbedLinks depends on SendOther | typed preview-only state,atomic parameter validation,no invented channel capability | PreviewGroupPermissions,optional details and preview_set_group_permissions | final Release adapter object probe checks default flags,dependency normalization,version/no-op,invalid mask/interval atomicity and channel denial | pass in preview;normal provider capability remains absent |

Pinned original sources:TD690d9209eebef6b2d4efc1778b2a100b9fa6d55f and lib_ui2485c73fa0d5bd387a218461467d048ba7203f6a. The existing native masks/checks/controls are reused;no artwork or importer counts changed (676 assets/22 support). rightsButton has20px content plus8px top/bottom padding;the media split's right region is70px with a20px separator. Existing power_expand is the same original info/edit/expand_arrow_small used by permissionsExpandIcon. Inline14px text/count and150ms arrow/slide animation follow AddInnerToggle;slow-mode labels use normalFont13 and source seek-center positions. The rights-toggle X/V geometry is ported from Ui::ToggleView::paintXV with xsize8,vsize5,vshift1,stroke2;the ordinary toggle retains its old path. Slow mode reuses the15px/3px slider painting;only explicitly marked instances jump to the nearest clicked stop. Existing scaling inputs are unchanged.

Preview state uses14 represented positive permissions:message text,nine media categories,add members,pin messages,own tags and group info. Only the current preview creator/member of a group may edit it. Channels/seeded non-creators/formal providers cannot invoke this helper. The text/link dependency is normalized before commit,and invalid flags or a slow-mode interval outside0/10/30/60/300/900/3600 makes no change. Current preview actor is the creator,so the new default-member restriction UI does not pretend to throttle that actor or enforce a remote server policy. Persistence/official/custom server permission mapping remains backend work after frontend completion.

Pass309 compilation exposed a fixture findChild on a non-Q_OBJECT subclass;the fixture now finds the named QPushButton and dynamically checks its actual type. Diagnostic310 found count overlap and unfinished checkbox animation in captures. The final count uses the same14px font/baseline as its source row;captures wait for actual animation completion. Diagnostic311/312 exercised the completed interaction path before the optimized build;none of those /Od executables is accepted or deployed. Failed/diagnostic artifacts are retained. The final Qt fixture also checks that a stale nested permissions page cannot save after generation change,and parent title/about drafts and chat composer survive normal nested Save/Cancel.

Final optimized Release SHA256 e35833b98c526e4189f8f16d637b49f5d32104234973d24564fbe1688a00719b. Serialized runtime groups: gui-windows2=36.402s/pass, gui1=21.885s/pass, full-light=119.006s/pass, full-dark2=151.747s/pass, notifications=9.997s/pass, tcp=5.97s/pass. TCP7/7 is real-product-path localhost validation;UI groups and focused light/dark2 are fixture-only/mock-only actual Qt. Source-only42/42 staged-export checks;745 compiled inputs across5 manifests and42 script hashes equal working/index/export. Final adapter probe source/object/executable/binary hashes are recorded in desktop-page-pass313-model-proof.json;the uniquely named313 probe files retain this version. Final red/blue/collapsed/expanded light/dark PNGs were manually inspected.

Strict1x original comparison remains26 failed/9 alignment-unverified;no baseline or threshold changed. Native desktop pipe remains unavailable after reconnect,so actual desktop/flicker review is unverified. Preview294 PID66024 and preview305 PID22516 remain responding;the accepted308 runtime is packaged separately without launching or closing existing windows. Both user mobile hashes remain unchanged/unstaged. Same-agent implementation/check/review by root only;no separate agent ran checks. No push. Overall REQ-5 TASK-5 stays partial:remaining management/invite links/roles/photo/history/reactions/etc,Boost/Checklist,advanced forwarding,album metadata,reaction catalogue/ownership,wallpaper extras and full visual comparison continue before backend completion/selective newer-upstream comparison.

Workflow learning:focused /Od builds and screenshot inspection before optimized/full regression caught concrete layout/fixture issues with less repetition. Source/build/runner freeze and serialized GUI groups remain enforced;no installed skill changed.
