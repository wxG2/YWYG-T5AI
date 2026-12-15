# YWYG host · 电脑端

Run commands from the **repository root**. [Setup](../docs/setup.md) · [中文手册](../docs/hardware.zh-CN.md) · [Security](../SECURITY.md)

| Task · 用途 | Command |
| --- | --- |
| Offline workshop · 独立拼豆工坊 | `python3 bead_workshop.py` |
| LAN receiver · 局域网接收端 | `python3 receive_photo.py` |
| Queue an image · 导入图片 | `python3 -m host.import_photo --help` |
| Make a sprite · 制作精灵图 | `python3 -m host.prepare_sprite --help` |
| Test a workflow · 测试工作流 | `python3 -m host.run_photo_workflow --help` |
| Chat bridge · 对话桥接 | `python3 -m host.chat_bridge --help` |

The preview runs without third-party packages. The receiver listens on all network interfaces. Use an isolated test network. The last four commands replace the previous top-level scripts of the same name.

独立工坊只需 Python 标准库。接收端监听全部网卡，请在隔离测试网络中运行。旧版根目录下的四个辅助脚本改用表中的模块命令，照片和角色目录保持原位。

## Source map · 代码导航

| Area | Source |
| --- | --- |
| Identity and history · 身份与对话 | [Character store](character_store.py) · [Chat bridge](chat_bridge.py) |
| Images · 图像 | [Import](import_photo.py) · [Pose extraction](sprite_preprocess.py) · [PNG encoding](prepare_sprite.py) |
| Workflow · 云端调用 | [Serial adapter](run_photo_workflow.py) · [C client and SDK](workflow_client/) |
| Browser · 网页 | [Shared HTTP helpers](local_web.py) · [Studio assets](studio/) · [Photo studio](photo_to_world/) · [Workshop](bead_workshop/) |
| World · 镜像 | [Snapshot receiver](world_web.py) · [Three.js viewer](world/) |
