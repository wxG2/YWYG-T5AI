# 角色语音工作流验证

2026-12-01。Mac 实云验证入口为 `workflow_variables_demo`。每次运行建立一个 Session，发送一轮角色对话。`--tts` 为文本输入开启音频接收，`--pcm` 从文件发送音频并接收 TTS。两种模式均校验一轮角色回复和非空 PCM 下行，收到 `EventEnd` 后保存 WAV。T5AI 使用本文「T5AI 语音链路」中的固件和验收步骤。

## 涂鸦云端配置

1. 在测试设备使用的 Agent 中打开现有工作流。角色分支继续使用 `CHARACTER_BG` 作为角色设定，`HISTORY` 作为此前问答，`USER_TEXT` 作为本轮用户输入。两项自定义变量声明为字符串，`HISTORY` 的值是 JSON 数组字符串。文本直接进入 `USER_TEXT`，PCM 经云端 ASR 后进入同一变量。角色分支沿用本地历史，关闭云端跨轮记忆。 [创建工作流](https://agentic-kit.tuya.com/docs/guides/create-workflow/) · [设备传递工作流变量](https://agentic-kit.tuya.com/docs/guides/workflow-variables/)
2. 把角色 LLM 的回复接到设备文本输出和 TTS 播报输出。使用 Agent 的默认音色，发布工作流到测试设备使用的 Agent。原有生图、图片下发和角色 JSON 分支继续走各自的输出。Mac 沿用 RTC TCP SDK 的 `tts.order.supports` 默认协商，期望 16 kHz、16-bit、单声道 PCM。 [创建工作流](https://agentic-kit.tuya.com/docs/guides/create-workflow/) · [音频格式](https://agentic-kit.tuya.com/docs/guides/audio-format/) · [创建 Agent](https://agentic-kit.tuya.com/docs/guides/create-agent/)
3. PCM 文件按 60 ms 一帧发送。客户端在 `tai_send_audio_start()` 前设置本轮的 `CHARACTER_BG` 和 `HISTORY`，由 SDK 一起写入 `EventStart`，再发送 `tai_send_audio_chunk()` 和 `tai_send_audio_end()`。沿用官方 Demo 的手动收尾配置，关闭云端 VAD 和语音打断。 [语音聊天教程](https://agentic-kit.tuya.com/docs/tutorials/chat/) · [官方 POSIX 音频 Demo](https://github.com/tuya/agentic-kit/blob/00a307c/examples/posix/ai/rtc-tcp-client/audio_chat_demo.c) · [RTC TCP Client](https://agentic-kit.tuya.com/docs/reference/rtc-tcp-client/)

RTC TCP 公共 SDK 未提供有文档依据的 Event 或 Session 级动态音色字段。`session_attrs_json` 里的 `tts.order.supports` 用来协商编码格式。官方的 `tuya_ai_role_bind()` 和 `tuya_ai_role_apply_edit()` 属于独立的 AI 角色业务 API，可绑定云端角色或编辑其音色，作用范围是设备绑定的云端角色。YWYG 的本地角色继续使用当前 Agent 的默认音色。 [RTC TCP Client](https://agentic-kit.tuya.com/docs/reference/rtc-tcp-client/) · [AI 角色管理](https://agentic-kit.tuya.com/docs/guides/ai-role-management/)

## Mac 复测

从项目根目录构建，使用现有环境变量 `TUYA_DEVICE_ID`、`TUYA_SECRET_KEY` 和 `TUYA_LOCAL_KEY`。

```sh
cmake -S host/workflow_client -B host/workflow_client/build \
  -DCMAKE_C_FLAGS=-DAGENTIC_KIT_LOG_LEVEL=2 \
  -DPython3_EXECUTABLE="$PWD/.venv/bin/python"
cmake --build host/workflow_client/build --target workflow_variables_demo -j 4

client="$PWD/host/workflow_client/build/workflow_variables_demo"
background="$(cat generated/characters/角色ID/character.json)"
history='[{"role":"user","content":"我叫小栗"},{"role":"assistant","content":"小栗你好。"}]'
cd generated

"$client" --soul-prompt "$background" --history "$history" \
  --text '请告诉我，你是谁，我叫什么？' --tts
"$client" --soul-prompt "$background" --history "$history" \
  --pcm /absolute/path/to/speech.pcm

# 把文件名替换成当前请求日志中 `[Workflow TTS saved]` 显示的文件。
afplay workflow-tts-XXXXXX.wav
```

PCM 输入为无文件头的 `s16le` 单声道 16 kHz 样本，最长 30 秒。已有录音可用 `ffmpeg -i speech.wav -f s16le -acodec pcm_s16le -ac 1 -ar 16000 speech.pcm` 转换。省略 `--history` 时，语音验证从 `[]` 开始。可传入符合大小限制的已有历史数组，验证命令不写入角色的历史文件。

成功的文本请求应打印 `[NLG content]`、`[Cloud TTS]` 和 `[Workflow TTS saved]`。PCM 请求还应打印 `[Cloud ASR]`，其中 `eof=1` 的 `data.text` 是最终识别结果。需核对 `EventStart`、ASR 的 `bizId` 和 `EventEnd` 指向同一轮，以及角色回复是否使用了录音内容与历史。

## RTC 下行组装

RTC TCP SDK 先按外层包类型 `TAI_PKT_AUDIO`、`TAI_PKT_TEXT`、`TAI_PKT_IMAGE` 分发到各自回调，再从对应的媒体头读取 `data_id`。`SessionNew` 由 SDK 写入数据 ID 协商负载，上行发送 API 使用各自的固定 ID。公共头文件列出的下行常量是已知 ID，公开接口没有给出所有工作流下行 ID 的分配表。官方音频 Demo 直接消费 `on_audio` 中的音频。实云看到同一轮的音频包与文本包可以使用相同的 `data_id=4`。 [SDK 参考](https://agentic-kit.tuya.com/docs/reference/rtc-tcp-client/) · [SDK 分发源码](https://github.com/tuya/agentic-kit/blob/00a307c68792d6de23a553714010ea13fdf70525/modules/rtc-tcp-client/src/tai_protocol.c) · [官方 POSIX 音频 Demo](https://github.com/tuya/agentic-kit/blob/00a307c68792d6de23a553714010ea13fdf70525/examples/posix/ai/rtc-tcp-client/audio_chat_demo.c)

客户端以单轮请求和 `EventEnd` 界定响应。SDK 会沿用最近读到的媒体事件标识，实测该标识可能与控制包的事件标识不同。音频在 `on_audio` 中按媒体头提供的 `data_id` 分开缓存，`START` 或 `ONE_SHOT` 建立流，后续片段按到达顺序写入对应缓存。客户端每轮最多接收 8 条音频流，共 4 MiB PCM。SDK 可以省略空音频 END 的回调，因此收到 `EventEnd` 后校验样本对齐并为每条非空 PCM 流各保存一个 WAV。ASR、NLG 和图像仍由各自的处理逻辑接收。

## T5AI 语音链路

YWYG 使用 TuyaOpen AI v2 的录音、Opus 编码、输入任务、网络和播放器。触屏按住与松开对应官方 HOLD 的输入开始和停止。Mac 8081 提供角色背景和近期历史，并按角色和 Event ID 存储完整语音问答。 [官方 HOLD](https://github.com/tuya/TuyaOpen/blob/91e070c6/src/ai_components/ai_mode/src/ai_mode_hold.c) · [官方聊天初始化](https://github.com/tuya/TuyaOpen/blob/91e070c6/src/ai_components/ai_main/src/ai_chat_main.c)

| 环节 | 旧版 YWYG | 官方 HOLD 与迁移后的 YWYG |
| --- | --- | --- |
| 录音 | 每轮打开音频设备，触屏 worker 从独立 PCM 环读帧 | 官方 `ai_audio_input` 持有板载设备，手动 VAD 门控，按 80 ms 向 SDK 输入任务交付 16 kHz、16-bit、单声道 PCM |
| 编码与发送 | 触屏 worker 同步发送 2560 B PCM，手写音频 END 和 EventEnd | 官方 SDK 输入任务将 PCM 编码为 Opus，负责发送、释放时清空输入及结束 Event。采用官方 T5 相机配置的 28 KiB 输入任务栈 |
| Session / Event | 每次按键重新请求 token 并创建、关闭 Session | SDK 连接就绪后预建 Session，同角色连续 Event 复用，换角色时关闭旧 Session。每次 EventStart 通过 SDK 注入新的 `CHARACTER_BG` 和 `HISTORY` |
| 网络 | 构建时替换 AI 协议、TLS 和 TCP 源码，试验非阻塞发送与写入期限 | 使用同版本未替换的 SDK AI v2 / TLS / TCP 和 SDK 重连。保留 16 KiB 协议分片容量以容纳既有动态参数上限 |
| 接收 | 自行接收 PCM、等待缓冲、判断完整回复 | SDK 音频接收和输出任务接入官方 MP3 播放器。YWYG 收集工作流 ASR / NLG，并校验 EventEnd 对应的 Event ID |
| 播放 | 应用注入 PCM、静音垫帧，并估算扬声器剩余时间 | SDK 解码和送往扬声器，以播放器完成事件收尾。工作流 EventEnd 可为未发空音频 END 的流结束输入，播放器继续消费已缓存数据 |
| 异常恢复 | 写入超时后由应用中止 TCP，下一轮重新申请 Session | SDK 回收断开的连接和 Session。应用结束录音、等待旧输入队列收尾、停止旧播放，然后允许创建下一 Event；失败的问答不写入角色历史 |

## 复测要点

在私有配置中让 `CHAT_BRIDGE_TOKEN` 与主机环境变量 `YWYG_VOICE_TOKEN` 一致。先验证文字角色卡，再验证按住录音、松开发送、收到文本和播放，最后检查同一角色的历史只增加一轮。避免分享设备日志、云端标识和录音。
