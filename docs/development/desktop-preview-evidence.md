# 完整桌面预览的 CI 证据目录

`validate_desktop_preview_ui.py` 直接运行时继续使用原有的
`artifacts/desktop-ui5-preview` 默认目录，各专用模式沿用原有后缀。
中央 `_sweep_validators.py` 通过既有 `EVIDENCE_ARGUMENTS` 向它传入
`--output-dir <evidence-root>/validate_desktop_preview_ui`。

Linux 和 macOS 的验证产物上传已包含 `artifacts/platform-sweep`。
显式路由让完整预览的结果与其他验证器位于同一证据根目录，避免截图留在
该上传范围之外。原有本地默认值、工作流任务和上传路径保持不变。

```text
python scripts/_sweep_validators.py --only validate_desktop_preview_ui.py --build-dir <正常构建目录> --qt-bin <Qt/bin> --evidence-root <新目录> --result-json <结果文件>
```

成功时保留 `run-result.json`、`interaction.log`、`interaction-manifest.json`
以及原始 PNG。失败或超时时保留原有的结果、日志、`diagnostic-manifest.json`
和 `diagnostics` 中已生成的原图。诊断清单继续标记 `diagnostic_only`，
失败不会成为 UI 通过，也不能保留为本轮成功清单。

完整预览的原有 720 秒期限和中央父进程的 750 秒期限不变，断言没有删除。
独立的自有超时控制只用于确认失败证据能够落盘，不替代完整正向流程。

此验证器使用隔离的内存预览提供者。其成功不是实际 Python API、账号权限、
支付购买或参考像素一致性的验收。字幕／录制等原有平台失败、实际服务联调、
系统集成、安装交付和第一、第二阶段完整验收继续分别记录。
