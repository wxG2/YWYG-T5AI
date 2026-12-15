[YWYG](../README.md) / [中文首页](../README.zh-CN.md) / [Setup](setup.md)

# From a photo to a resident

## 1. A receipt and a result are different events

[The camera](../src/main.c) queues a JPEG in a [flash spool](../src/photo_spool.c). The host answers `HEAD /photo` with protocol version 1. A matching acknowledgement for `POST /photo` lets the device retire its queued photo. The host stores input under `photos/`. A full generation queue can return 503 even after storage. Retries must retain the photo ID.

[The receiver](../receive_photo.py) can run without generation. With a workflow port, a worker consumes up to eight waiting jobs and invokes [the serial and workflow adapter](../host/run_photo_workflow.py). A result token is a bearer capability. Restarting loses in-memory jobs. Keep tokens and request URLs out of logs.

## 2. A sprite can exist without a resident

[Preprocessing](../host/sprite_preprocess.py) extracts the first pose from matching sheets. Two compatible inputs give two 32 × 32 world frames side by side and two 64 × 64 portrait frames stacked vertically. A single input can yield a static image. Near-white edge removal can damage pale subjects.

[The store](../host/character_store.py) accepts local IDs matching `[a-z0-9_]{1,32}`. A named profile must fit 12,000 UTF-8 bytes. A typical directory looks like this (illustrative, no actual user data).

```text
generated/characters/lantern_202601010900/
  character.json     {"name":"Lantern"}
  history.json       []
  image_1.jpeg       original workflow output, extension varies
  sprite.png         world art
  portrait.png       optional detail view
```

The profile is published last. Missing or invalid profile data can leave usable art without chat. [Device storage](../src/world_save.c) keeps the ID with a placement. A map slot can be reused, so a slot number cannot identify a conversation. Rephotographing an object does not establish that it is the same resident.

## 3. Two conversation paths

[Text](../host/chat_bridge.py) goes through the host workflow client. [Direct voice](../src/voice_chat.c) sends audio from the board and uses the bridge for context and completed turns. The bridge checks the voice token and rejects conflicting reuse of a turn ID. The token does not protect the whole TCP service.

History is stored per ID. The prompt takes the newest complete question/answer pairs that fit **10 turns, 6,000 history bytes and 15,000 serialized parameter bytes**. The on-disk record can be longer. This is recent context, with no demonstrated long-term retrieval or autonomous planning.

## 4. One authoritative world

[World sync](../src/world_sync.c) sends a full layout or a lightweight pose to `/world/sync`. The [mirror](../host/world_web.py) expects a 15 × 10 grid and up to 16 material slots. A mismatched pose gets HTTP 409 to request a new snapshot. The mirror marks an inactive device offline after eight seconds. Closing the viewer neither deletes residents nor starts a simulation.

The [workshop](../bead_workshop.py) reads local character images in receiver mode. Its standalone entry serves only allowlisted assets and an empty character endpoint. Pixel sampling, color matching, undo and exports live in the browser.

## 中文速读

- **接收与生成分开。** 设备确认上传后可以释放照片，工作流仍可能失败。队列满时，即使照片已经保存也可能返回 503。重启会丢失内存任务。
- **素材与身份分开。** 合格的角色包最后发布设定文件。设定缺失时仍可能得到图片。地图槽位可以复用，对话按 ID 归档，重拍不会自动认领原角色。
- **文字与语音路径不同。** 文字经主机客户端，直连语音由板端传音频。历史按完整问答选取，最多十轮，同时受 6,000 字节历史和 15,000 字节参数预算限制。磁盘历史可能更长。
- **小镇以板端为准。** 网页只读镜像，姿态包与布局不匹配时以 409 请求重发全量。八秒未同步显示离线。独立工坊不连接设备、不读取角色目录。
