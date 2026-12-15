# 角色聊天桥接

新角色使用 `<角色名拼音>_<YYYYMMDDHHmm>` 作为本地 ID，同一分钟内重名时会追加序号。Mac 将角色背景保存在 `generated/characters/<id>/character.json`，T5 将 ID 与 World 中的角色图片一起保存。已有的 32 位十六进制 ID 仍可读取原来的 `generated/characters/<id>.json`。放置素材时，T5 在后台按角色 ID 获取并缓存资料。每一轮向工作流发送 `CHARACTER_BG` 和 `HISTORY`，并把本轮用户输入作为 `USER_TEXT`。角色 ID 只在 T5 和 Mac 之间使用。

## 启动服务

在项目根目录创建并激活 Python 3.11 虚拟环境，安装构建依赖并编译客户端。

```sh
python3 -m venv .venv
source .venv/bin/activate
python -m pip install -r requirements.txt
cmake -S host/workflow_client -B host/workflow_client/build
cmake --build host/workflow_client/build --target workflow_variables_demo -j 4
```

按[安装步骤](hardware.zh-CN.md#从-mac-测试图像工作流)准备好 `.venv` 后，在 Mac 上用一条命令开启照片接收、自动生成和角色聊天。将示例串口替换为 T5 的实际串口。

```sh
.venv/bin/python receive_photo.py --workflow-port /dev/cu.YOUR_T5_PORT --chat
```

看到 `Waiting for photos on port 8080` 和 `Chat bridge listening on 0.0.0.0:8081` 后即可使用。Ctrl+C 会停止两个服务。T5 使用 `include/camera_wifi_config.h` 中的 `PHOTO_RECEIVER_IP` 作为 Mac 的地址。修改固件配置后，需要重新构建并烧录。

只需要聊天桥接时，可以运行 `.venv/bin/python -m host.chat_bridge --serial-port /dev/cu.YOUR_T5_PORT`。`--serial-port` 通过调试命令读取设备凭据，也可以省略该选项并设置环境变量 `TUYA_DEVICE_ID`、`TUYA_SECRET_KEY` 和 `TUYA_LOCAL_KEY`。

## 拍照绑定与手动导入

T5 拍照上传后，如果云端返回含非空 `name` 的角色 JSON，Mac 会自动绑定角色并把带 ID 的透明 PNG 下发到相册。云端未返回有效角色 JSON 时，图片仍会进入相册，可作为普通素材使用。

每次拍照由 T5 主动上传 JPEG，Mac 收到后返回该照片的结果令牌，再在后台调用工作流。T5 在相机、相册和 World 中都能继续查询待处理任务，旧任务仍在生成时也会查询新任务。上传成功后，T5 会在临时断网时保留令牌，联网后继续取图。Mac 照片服务重启会清空任务状态，已保存到磁盘的照片和角色文件仍可使用。

真机复测时，在 World 中聊天超过五分钟后回到相机拍照，确认 Mac 打印 `Queued image workflow`，并在 T5 相册看到生成图。也可以在生成期间断开 T5 的 Wi-Fi，恢复后确认同一张图进入相册。若 Mac 打印了 `Sprite ready for device`，可继续对照 Mac 的 `Image result sent` 和 T5 的 `Generated image saved to album` 判断传输与保存是否完成。

也可以手动绑定现有图片和 JSON。每次指定一张图片：

```sh
.venv/bin/python -m host.import_photo generated/YOUR_CHARACTER.png \
  --character-bg generated/workflow-output-1hic6g.json
```

命令会输出新角色的 ID，将原图、JSON 和转换后的 `sprite.png` 保存到 Mac 的角色目录，再把 PNG 和 ID 加入发送给 T5 的队列。等待接收服务提示导入完成。为其他角色重复操作时，请分别指定各自的图片和 JSON。

请保留生成的角色目录：删除或移动该目录后，T5 将无法继续与对应角色对话。如果命令输出 ID 后导入失败，角色目录仍会保留在 Mac 上；重试会生成另一个 ID。

在 T5 上打开 World，刷新素材栏，选择导入的图片并放置。面向已绑定的角色，等光标和 **Chat** 高亮后，点击 **Chat** 打开角色卡。卡片左侧展示像素角色，右侧可滑动查看名称、物种、性格和故事。资料来自已有的角色缓存。点击「开始聊天」，等按钮显示「录音中」后说话，松手发送。聊天页右侧显示本轮识别结果与逐步收到的角色回复，左侧保留角色和语音按钮，右上角可调音量。

真机验收时，先点「返回」确认可回到 World。再从卡片进入聊天，确认按下、开录、松手、等待回复与扬声器播放对应按钮状态。请角色讲一个长故事，确认正文自动换行，回复追加时跟随末尾，向上拖动后可回读。开始下一轮录音时应清空上一轮字幕。再分别在准备时快速松手、播放时退出，以及退出后换角色，检查字幕和语音状态。

未绑定角色的放置物仍可作为普通素材使用。如需为它绑定角色，可用相应的 JSON 重新导入并放置。

聊天页每次打开先展示角色开场白，之后只显示当前一轮字幕。角色的持续记忆来自 Mac 保存的历史。T5 相册使用内存存储，未放置的导入图片会在重启后丢失，已放置的图片及其 ID 保存在 World 存档中。T5 重启后仍需要访问 Mac 上的角色目录。

## 聊天字体和固定文本测试

T5AI 构建使用 LVGL 9.1.0，文本编码为 UTF-8。正文自动换行，字幕区沿纵向滚动。设备收到最终 ASR 后显示识别文本，并随 NLG 片段到达更新回复。

字库由 Adobe 思源黑体 2.005 的简体字形生成，共 8913 个字形，包含全部 8105 个规范汉字、可打印 ASCII、常用中英文标点及 LVGL 内置拼音候选。聊天正文、角色名、角色卡资料和语音按钮复用该字库，界面图标沿用 Montserrat 14 回退。字表外的汉字及 emoji 可能显示为缺字。 [TuyaOpen 字体自定义](https://tuyaopen.ai/zh/learn/lvgl-font-change-tutorial) · [Unihan kTGH](https://www.unicode.org/reports/tr38/#kTGH) · [字库和许可证](../third_party/source-han-sans/)

| 16 像素配置 | 字库只读数据 | AP Flash | OTA 分区 | AP 静态 RAM |
| --- | ---: | ---: | ---: | ---: |
| 2 bpp | 664.8 KiB | 2308 / 3584 KiB | 65.3% | 84220 B |
| 4 bpp（固件采用） | 1173.3 KiB | 2820 / 3584 KiB | 76.9% | 84220 B |

模拟器对比中，2 bpp 的 4 级透明度可辨认固定文本，4 bpp 的 16 级透明度让密笔画字的边缘更平滑。4 bpp 保持正文 16 像素，字体行高为 21 像素。位图、字形表及映射表均链接到 Flash 的 `.rodata`，字库对象的 `.data` 和 `.bss` 均为 0 字节。LVGL 渲染时使用逐字形的绘图缓冲。

在项目根目录使用 CMake 和 C 编译器运行本机回归测试。`TUYAOPEN_DIR` 可指定 SDK 目录，默认是 `~/agent/TuyaOpen`。

```sh
sh tests/run_chat_font_test.sh
.venv/bin/python -B -m unittest discover -s tests -p 'test_*.py'
```

如需重新生成字库，从 Adobe 2.005R 下载 `SourceHanSansSC-Regular.otf`，将 `lv_font_conv@1.5.3` 放入 `PATH` 后运行下列命令，再按项目的 TuyaOpen 步骤构建固件。 [Adobe 字体源文件](https://raw.githubusercontent.com/adobe-fonts/source-han-sans/2.005R/OTF/SimplifiedChinese/SourceHanSansSC-Regular.otf) · [lv_font_conv](https://github.com/lvgl/lv_font_conv)

```sh
python3 third_party/source-han-sans/generate.py /path/to/SourceHanSansSC-Regular.otf \
    ~/agent/TuyaOpen/src/liblvgl/v9/lvgl
```

## 短期记忆

发布聊天工作流时，在对话节点中引用字符串变量 `CHARACTER_BG` 和 `HISTORY`，并关闭云端跨轮记忆。将 `HISTORY` 作为此前对话记录使用，其值为 JSON 数组字符串，每条记录含 `role` 和 `content`，新角色从 `[]` 开始。

Mac 收到有效回复后，将完整的一问一答原子写入该角色的 `generated/characters/<id>/history.json`。重开对话时继续读取同一文件。每轮发送最近连续的完整问答，最多 10 轮、6000 个 UTF-8 字节，合并角色背景后的序列化大小可能进一步缩短这个窗口。

真机验收时，告诉角色 A「我叫小明」，关闭面板后重开 A 再问自己的名字。随后打开从未收到这条信息的角色 B，问同样的问题。A 应记住这条信息，B 应只依赖自己的历史。

## 网络与接口

`chat_bridge_open(host, port, character_id)` 打开一个角色会话。在工作线程中依次调用 `chat_bridge_send`，结束后关闭连接。调用这些接口前需释放显示锁。用户输入上限为 2048 个 UTF-8 字节，编码后的请求上限为 4096 字节，编码后的回复上限为 8192 字节。Mac 独立处理最多 16 个连接，短请求无需等待已有文本连接完成。

`chat_bridge_get_info` 在单独的连接上发出 `mode: "info"` 握手，读取 `name` 和 `first_greeting`。服务返回资料后关闭连接，全程只读取角色设定。设备可使用 129 字节和 1025 字节的缓冲区，包含字符串结束符。缺少名字时使用角色 ID，缺少开场白时返回空字符串。默认文本聊天握手还会返回 `recent_history`。

文本聊天和角色卡沿用原有握手。T5AI 直连语音的上下文和历史回写请求使用 `YWYG_VOICE_TOKEN` 校验。TCP 流量未加密，服务用于可信局域网。聊天握手就绪后，Mac 收到首条文本时才启动工作流客户端。 [直连语音配置与验收](voice-workflow.md#t5ai-语音链路)

排查底层文本接口时，在 Mac 的聊天桥接启动命令末尾加上 `--workflow-logs`，然后通过文本接口重发一条消息。终端会显示角色握手是否通过，以及工作流的连接或回复错误。该选项也会输出对话内容。
