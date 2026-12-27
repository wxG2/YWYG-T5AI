[![YWYG · You Want? You Get! 从屏幕里的小猫到手里的拼豆](docs/assets/ywyg.svg)](#75-秒实机演示)

<div align="center">

[English](README.md) · **简体中文**　／　[观看演示](#75-秒实机演示) · **[在线拼豆](https://wxg2.github.io/YWYG-T5AI/zh/)** · [快速开始](#没有开发板也能试) · [硬件手册](docs/hardware.zh-CN.md) · [路线图](#路线图)

</div>

# YWYG · You Want? You Get!

**拍下身边的小东西，给它在像素小镇里安个家。**

实机演示里，虎斑猫「虎糕」从一张照片变成了有名字、有故事的居民。打开浏览器里的拼豆工坊，选中同一只虎糕，调整色卡、逐格修改，最后就能照着图纸把它拼出来。

YWYG 是一款基于 **Tuya T5AI** 的实验性相机游戏。开发板运行小镇，电脑处理图像、按角色保存对话。生图和问答依赖自行配置的涂鸦云端工作流。

> **硬件原型。** 无需开发板即可试用下方的离线工坊。完整拍照体验需要自行准备开发板和云端配置。[组件许可](THIRD_PARTY.md) · [网络与隐私](SECURITY.md)

## 75 秒实机演示

https://github.com/user-attachments/assets/9dacc1f5-1e93-4766-ac29-691eddf533c7

| 时间 | 看点 |
| --- | --- |
| 00:00 | 纸巾包和毛绒挂件分别变成紫棉、小火橙。 |
| 00:08 | 双帧待机，在触屏上移动、放置，翻看小火橙的性格和来历。 |
| 00:27 | 问紫棉的生日。告诉方糖小方「我叫小明」，下一轮再问「我叫什么？」 |
| 00:44 | 从猫咪原照一路看到虎糕的档案、拼豆图纸与手工成品。 |

[查看中英双语分镜 →](docs/demo.md) 影片剪短了部分等待时间。记住上一轮的名字展示了短期上下文，角色自主生活仍是研究目标。

## 没有开发板也能试

**[打开拼豆工坊 →](https://wxg2.github.io/YWYG-T5AI/zh/)**　无需安装或登录。试拼小橘猫，或导入自己的照片，逐格修改，再下载 PNG 图纸和 CSV 用量清单。图片只在浏览器里处理。

[![拼豆工坊中的橘猫图纸、色卡和导出面板](docs/assets/workshop.zh-CN.png)](https://wxg2.github.io/YWYG-T5AI/zh/)

### 离线运行

准备 Python 3.11+ 和现代浏览器，在仓库根目录运行

```sh
python3 bead_workshop.py
```

1. 打开终端打印的 **127.0.0.1** 地址，端口每次自动分配。
2. 选择「试拼砖路橘」或「导入图片」，看看照片如何变成色号网格。
3. 调整尺寸，擦掉一格再撤销。选择「下载 PNG 图纸」或「导出用量 CSV」。

独立预览只用 Python 标准库，图片在浏览器内转换，无需账号、模型或硬件，也不读取已有角色库。按 Ctrl+C 退出。

**已有 T5AI？** 按[硬件手册](docs/hardware.zh-CN.md)先收一张 JPEG，再尝试网页镜像。[角色聊天](docs/chat-bridge.md)和[语音工作流](docs/voice-workflow.md)还需要已激活设备和自己配置的云端服务。

## 一个居民是怎样诞生的

[板端固件](src/) · [电脑端服务](host/) · [测试](tests/) · [构建工具](tools/)

```mermaid
flowchart LR
  T[T5AI 相机] -->|JPEG| H[电脑接收端]
  H -->|可选| A[涂鸦工作流]
  A -->|图片和设定| H
  H -->|精灵图和 ID| W[T5AI 小镇]
  W -->|地图和姿态| V[浏览器镜像]
  H -->|本地角色包| B[拼豆工坊]
  W <-->|角色资料和近期对话| C[聊天桥接]
  C <-->|文本| A
  W <-->|直连语音| A
```

| 环节 | 从哪里读代码 |
| --- | --- |
| 拍照 | [离线队列](src/photo_spool.c)在断网时暂存 JPEG。[接收端](receive_photo.py)确认照片落盘后，生图仍可能失败。 |
| 身份 | [角色目录](host/character_store.py)通过本地 ID 关联[精灵图](host/sprite_preprocess.py)、立绘和历史。缺少有效名字时仍可交付普通素材。 |
| 小镇 | [板端存档](src/world_save.c)保存 15 × 10 地图的布置。[网页](host/world/diorama.mjs)只读展示[同步状态](host/world_web.py)。 |
| 对话 | [聊天桥接](host/chat_bridge.py)在字节预算内最多选取十轮完整问答。[语音](src/voice_chat.c)走板端音频链路。 |
| 手作 | [图纸算法](host/bead_workshop/pattern.mjs)匹配色卡、限制颜色、统计用量，[渲染器](host/bead_workshop/render.mjs)负责导出。 |

[架构与故障边界](docs/architecture.md) · [测试与贡献](CONTRIBUTING.md)

## 路线图

**原型已实现** · 拍照、存档与放置、角色卡、短期上下文和拼豆编辑。生图与语音已在特定配置下演示。

**实验中** · 配网、直连语音、BLE 集成和网页镜像仍需跨 SDK 版本及网络环境复验。

**近期任务**

- [ ] 固定可公开获取的 SDK 版本，复现固件构建，补齐 BLE 适配说明。
- [ ] 提供可再分发的离线角色包与工作流响应样例。
- [ ] 为设备通信加入认证，确保云端连接严格验证证书。
- [ ] 为角色工作室和拼豆工坊补齐英文界面。

**三人小镇** · 谁答应送水，谁真正把水送到了？[离线实验](world_runtime/)用固定输入推进一天，检查移动、资源归属和约定履行。另一个 [Ollama 实验](local_town/)让模型在有限轮次内选择私语或交付。两个实验独立运行，尚未接入开发板。

## 许可与署名

YWYG 的原创源代码采用 [Apache License 2.0](LICENSE)。项目基于 [TuyaOpen](https://github.com/tuya/TuyaOpen) 和 [Agentic Kit](https://github.com/tuya/agentic-kit) 开发。第三方组件保留[各自的许可证和署名](THIRD_PARTY.md)。照片、录音、视频、美术和色卡数据不在代码许可范围内。

请使用自己的设备凭据和云端工作流，按[配置示例](docs/hardware.zh-CN.md#配置-wi-fi-和接收端)在本地填写参数。
