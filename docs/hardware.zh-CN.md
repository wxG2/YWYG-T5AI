# T5AI 硬件与主机操作手册

[返回首页](../README.zh-CN.md) · [English setup](setup.md)

> 以下记录原型的开发流程。先阅读[安全边界](../SECURITY.md)。摄像头接收端监听所有网卡，限隔离实验网络。当前 BLE 实验依赖 SDK 适配，尚未验证全新 TuyaOpen 环境下的烧录。云端工作流需自行配置。

T5AI 相机预览、触屏拍照、板载相册，以及通过 Wi-Fi 将 JPEG 图片上传到电脑。

## 配置 Wi-Fi 和接收端

在此目录下，根据示例创建私有配置头文件：

```sh
cp -n include/camera_wifi_config.example.h include/camera_wifi_config.h
```

编辑 `include/camera_wifi_config.h`，设置 2.4 GHz Wi-Fi 的 SSID、密码，以及 Mac 当前的局域网 IP 地址。电脑和 T5AI 开发板必须连接到同一网络。请勿将此私有头文件提交到 Git。

## 在 Mac 上接收照片

```sh
python3 receive_photo.py
```

接收端监听 TCP 端口 8080，并将收到的 JPEG 图片写入此脚本同目录下的 `photos/`。启动日志会打印目标目录的绝对路径。如果 macOS 防火墙询问，请允许 Python 接收入站连接。

### 离线照片传送

T5 会在开发板 60 KiB 的 LittleFS 用户分区中，按先进先出（FIFO）的顺序暂存最多三张待传 JPEG 图片。建议按两张待传照片、每张约 20 KiB 规划。实际容量取决于 JPEG 大小和文件系统开销。如果缓存已满，新照片仍可保存到板载相册，较早排队的待传照片会继续保留。相册使用 RAM，重启后会清空；待传照片则会在恢复供电后继续上传。

上传工作线程会检查 Wi-Fi 站点连接及其 IP 地址，在已连接时记录 RSSI，并通过 HTTP 探测 Mac 接收端。配对 QR 码后，开发板依靠 TuyaOpen 的网络管理器重新连接。使用静态凭据时，只有当站点失去可用连接后才会重试。如果 Mac 接收端不可用或拒绝上传，工作线程会等待 2 秒再试，每次失败后等待时间翻倍，最长为 60 秒。Wi-Fi 恢复事件会清除等待时间并唤醒工作线程。

安装此固件时，请更新并重启 `receive_photo.py`。新固件会先通过 `HEAD /photo` 检查接收端是否支持上传，然后使用带有 `X-Photo-Id` 的 `POST /photo` 发送 JPEG。收到匹配的 HTTP 200 确认后，开发板会释放对应的待传文件。请将 `photo-<id>.receipt` 与对应 JPEG 一起保存在 `photos/` 中。回执可让 Mac 在重试时返回原始结果令牌，并跳过重复的工作流提交；即使接收端重启也能做到这一点。旧版固件仍可上传不带 ID 的 JPEG。

## 构建和烧录

将 TUYAOPEN 设为 SDK 的绝对路径。在仓库根目录加载 TuyaOpen 环境，并在当前工作目录保持为 YWYG 时调用其 CLI：

```sh
source "$TUYAOPEN/export.sh"
python "$TUYAOPEN/tos.py" build
python "$TUYAOPEN/tos.py" flash -p /dev/cu.YOUR_T5_PORT
```

开发板配置位于 `app_default.config`。构建时会对构建目录内的 TuyaOpen KV 源码副本应用 `patches/tuyaopen-kv-psram.patch`，原 SDK 目录保持原样。使用常规 TuyaOpen 流程，将生成的镜像烧录到开发板。

启动后打开相机视图并点击快门。拍摄的图像会短暂显示，然后恢复预览。状态标签会显示照片是否已排队、上传是否正在等待连接，或 Mac 是否已接收照片。

## 使用 App QR 码配网

创建私有头文件，并填写授权列表中尚未使用的设备 UUID 和 AuthKey，以及与已发布 Agent 关联的产品 PID：

```sh
cp -n include/camera_pairing_config.example.h include/camera_pairing_config.h
```

编辑文件中的三个值，然后按上文所述构建并烧录固件。请妥善保管该头文件。`camera_wifi_config.h` 仍需提供 Mac 接收端地址。存在配网头文件时，设备会从 App QR 码获取 Wi-Fi 凭据，并与云端激活数据一同保存。

在开发板上点击 **Scan Wi-Fi QR**。在 Smart Life App 中添加匹配产品类别的设备，并选择相机 QR 码配网方式。让手机连接到 2.4 GHz 网络，输入该网络的 Wi-Fi 凭据，然后将开发板相机对准手机显示的 QR 码。保持 QR 码可见，直到开发板显示 **Connecting to cloud...**，且 App 报告配对成功。MQTT 连接成功后，开发板会显示 **Cloud connected**。App 令牌会过期。如果扫描后配网超时，请重启开发板并生成新的 QR 码。

如果未激活的开发板显示 **Wi-Fi setup unavailable**，请确认构建时包含私有配网头文件，并检查其中的 UUID、AuthKey 和 PID。

QR 码扫描使用 `third_party/quirc` 中附带的 ISC 许可 quirc 库。扫描器接收开发板的 480 × 480 UYVY 相机帧，并将其缩小到 240 × 240。

### 已激活设备切换 Wi-Fi

1. 将 Mac 接入目标网络，并确认该网络提供 T5AI 可扫描的 2.4 GHz SSID。启动照片接收端，确认 `camera_wifi_config.h` 中的 `PHOTO_RECEIVER_IP` 和 `PHOTO_RECEIVER_PORT` 指向 Mac 当前的局域网地址。
2. 在开发板点击 **Scan Wi-Fi QR**。看到 **Point camera at Wi-Fi QR** 后，把目标网络的标准 Wi-Fi QR 码放在取景框内。摄像头会自动扫码。支持可见的 WPA/WPA2 个人网络和开放网络。
3. 开发板扫描目标 SSID，通过 TuyaOpen netmgr 试连并等待 DHCP，然后从同一子网请求 Mac 的 `HEAD /photo`。收到 HTTP 200 和 `X-Photo-Protocol: 1` 后保存新凭据，并显示 **Wi-Fi saved; Mac reachable**。DHCP 或 HTTP 探测失败时，开发板恢复原有 Wi-Fi 凭据并尝试重连；若旧 AP 暂时不可用，netmgr 继续重试。
4. 验证时，先记录 App 中的设备和 World 中已有的布置。切换后检查串口里的新 IP 和 **Cloud connected** 日志，再重启开发板，确认它连接同一目标网络、仍使用原来的 App 设备，并且 World 中的布置仍在。用同一个可见 SSID 的错误密码重新测试，确认开发板恢复之前可用的网络。

切换流程只更新 TuyaOpen 用于启动重连的 Wi-Fi 凭据。请继续使用同一套设备授权配置，并使用保留数据分区的常规固件写入方式。

## 从 Mac 测试图像工作流

此工作流示例使用已激活设备的凭据。若要进行本地开发，请在私有的 `camera_pairing_config.h` 中添加 `#define CAMERA_DEBUG_CREDENTIAL_EXPORT 1`，然后重新构建并烧录开发板。这会启用 UART0 上的 `ywyg_credentials` 命令，波特率为 115200。任何能够访问该端口的人都能读取设备凭据。调试完成后，请移除此定义并重新烧录。

关闭所有正在使用该串口的串口监视器，然后在此目录中使用本地保存的 JPEG 运行工作流演示：

示例：
```sh
.venv/bin/python -m host.run_photo_workflow \
  --port /dev/cu.YOUR_T5_PORT --image photos/example.jpg \
  --prompt 'Preserve the subject and redraw the photo as a pixel illustration.'
```

脚本通过 USB 读取凭据，并通过进程环境将其传给 Agentic-kit 示例，不会将凭据写入文件。如果设备所在区域不是默认的 AY 区域，请使用 `--region`；只有工作流使用这些自定义输入时，才需要添加 `--case ACTION COUNT`。仅当工作流向设备发送完整图像流时，示例才会保存图像。生成的图像默认存入 `generated/`；可用 `--output-dir` 指定其他目录。

首次使用自动生成和角色聊天时，在项目根目录创建虚拟环境并安装依赖。

```sh
python3 -m venv .venv
.venv/bin/python -m pip install -r requirements.txt
```

如果还没有构建工作流客户端，先完成[一次性构建](chat-bridge.md#启动服务)。停止旧的接收端和聊天桥接后，用下面一条命令启动照片接收、自动生成和角色聊天。示例工作流使用 go 触发生图，实际提示词取决于你配置的工作流。

```sh
.venv/bin/python receive_photo.py \
  --workflow-port /dev/cu.YOUR_T5_PORT \
  --chat \
  --prompt "go"
```

`--prompt` 控制图像生成。等排队任务完成后，可以按 Ctrl+C 停止两个服务，再用新提示词运行同一条命令。

分成两个端口的原因：分开端口主要是因为它们使用不同的通信方式。照片接收端处理 HTTP 请求，聊天桥接端处理持续连接的 JSON 消息。分开监听让两套服务各自处理自己的连接。这样可以并行工作，但并行本身不要求必须用两个端口。后续也可以用一个服务根据请求类型分流，但现在先以简单实现优先。

保持已激活的 T5 通过 USB 连接，并关闭串口监视器。上传确认表示 JPEG 已收到。生成状态请查看接收端的终端输出。接收端会依次处理最多八张等待中的照片。如果队列已满，它会保存 JPEG 并返回 HTTP 503，让 T5 使用相同的照片 ID 重试。每次成功接收上传都可能触发云端请求，因此只应在可信网络中启用此模式。停止接收端会丢弃排队的任务，但 JPEG 和回执仍会保留在磁盘上。若要恢复丢失的工作流任务，请使用已保存的 JPEG 运行 `host/run_photo_workflow.py`。本地演示禁用了 TLS 验证，仅适用于受控的开发环境。

启用结果功能的 T5 固件还会为每次排队上传分配唯一的随机结果令牌。T5 会在后台工作线程中向 Mac 轮询结果，并将完成的图像保存到相册。对白底横排四姿势图，Mac 分别提取两张图的最左姿势，按首帧检测到的 `unfake` 像素网格对齐，两帧共用裁剪范围和缩放比例。World 使用 32 × 32 的两帧横拼图；角色卡独立导出每帧 64 × 64 的 `portrait.png`，两帧竖排。只有首张四姿势图可用时生成静态图。其他布局沿用 `host/prepare_sprite.py` 的普通素材处理。当工作流返回有效且 `name` 非空的角色 JSON 时，Mac 会分配一个由拼音和时间戳组成的 ID，并将所有原始图像、`sprite.png`、`character.json` 和空的 `history.json` 保存到 `generated/characters/<id>/`。T5 会将精灵图保存为 `c_<id>.png`；将其放入 World 后会保存对应 ID，并启用[角色聊天](chat-bridge.md)。如果角色 JSON 缺失或无效，原始图像会保存到 `generated/`，精灵图仍会发送，但不会绑定角色。普通素材默认使用 `box` 缩放滤镜，两条处理路径都移除与边缘相连的近白色背景；这种启发式处理可能会保留背景，或误删部分主体的浅色区域。如果处理失败，任务会失败，原始图像仍保留在 `generated/`。已完成的任务会在 15 分钟后过期；重启接收端也会清除待处理任务。图像保存后，设备会显示 `Generated image saved`，否则会报告失败或超时。如果相册已经打开，请关闭后重新打开以刷新列表。

本地结果端点使用未加密的 bearer token，而非经身份验证的 TLS：任何能够监听网络流量的人都可以获取结果，现有上传端点也未进行身份验证。仅在可信网络中使用此开发配置。相册使用 RAM，设备重启后照片会丢失；超过 20 张上限时，最旧的照片会被移除。

### 验证离线队列

1. 保持 Wi-Fi 连接，停止 Mac 接收端。拍照并确认相机返回预览界面，且显示 `Queued: Mac receiver unavailable`。继续拍照，直到出现 `Upload queue full`，并记录成功排队的照片数量。
2. 重启 T5，然后重新启动 Mac 接收端。确认待传照片按拍摄顺序到达，且每张照片都生成一个 JPEG 和一个回执。使用 `--workflow-port` 启动接收端，以验证每张照片都会启动一个工作流。
3. 在 Mac 接收端运行时关闭 Wi-Fi 接入点，再拍摄一张照片，然后重新开启接入点。确认 T5 报告 Wi-Fi 已恢复，并送达待传照片。

在项目根目录运行 Mac 接收端测试：`.venv/bin/python -m unittest discover -s tests`。完成 T5 构建后，主机端 LittleFS 测试可使用相同的 SDK 头文件和库源文件。

```sh
sdk_dir=$TUYAOPEN
adapter_dir="$sdk_dir/platform/T5AI/tuyaos/tuyaos_adapter/include"
lfs_dir="$sdk_dir/src/tal_kv/littlefs"
test_dir=$(mktemp -d)
cc -Wall -Wextra -Werror -fsanitize=undefined -g -Isrc -I.build/include \
  -I"$sdk_dir/src/common/include" -I"$sdk_dir/src/tal_system/include" \
  -I"$adapter_dir/utilities/include" -I"$adapter_dir/flash" -I"$lfs_dir" \
  tests/test_photo_spool.c src/photo_spool.c "$lfs_dir/lfs.c" "$lfs_dir/lfs_util.c" \
  -o "$test_dir/spool" &&
(for phase in seed recover interrupt verify; do "$test_dir/spool" "$phase" "$test_dir/flash" || exit 1; done)
```

## 从 Mac 导入图像

### 网页生图并发送到 T5

用 `--workflow-port` 启动或重启 Mac 照片接收端，保持已激活且支持串口读取凭据的 T5 通过 USB 接到 Mac，并让两台设备处于同一个局域网。在运行接收端的 Mac 上打开[角色工作室](http://127.0.0.1:8080/photo-to-world/)。

选择或拖入一张 JPG、PNG 或 WebP 图片，点击「生成并送往 T5」。浏览器会将图片转换为 JPEG，接收端按启动命令里的提示词调用工作流。生成成功后，接收端会自动把 PNG 和可用的角色 ID 加入 T5 导入队列。关掉网页后，只要接收端继续运行，任务仍会继续，离线的 T5 恢复连接后可领取素材。重启接收端会清空待处理任务。

看到「角色已保存到 T5」或「素材已保存到 T5」后，在 T5 的 World 中刷新素材栏，选中生成的素材并按 **Put** 放置。

素材生成后，即使 T5 还在等待联网，也可以点击「用这个角色做拼豆」或「用这个素材做拼豆」，在工坊生成初版图纸。已绑定的角色会加载工坊的角色原图，普通素材会加载生成的 PNG。两个工作室可通过顶部导航切换。

### 从命令行导入

按上文所述启动 `receive_photo.py`，可选择是否带 `--workflow-port`。将 T5 和 Mac 连接到同一网络，并确认接收端地址与固件中的 `PHOTO_RECEIVER_IP` 一致。在 Mac 上排队一个或多个本地图像：

```sh
python3 -m host.import_photo ~/Pictures/example.png ~/Pictures/photo.jpg
```

该命令使用与工作流结果相同的规则转换图像，并将其加入正在运行的接收端队列。T5 大约每五秒检查一次导入队列，将图像保存到现有相册，并确认每次保存。命令会报告图像已排队；收到确认后，接收端会打印 `Image imported into device album`。内存中最多可等待八张图像。请保持接收端运行，直到它报告完成；重启接收端会清空导入队列。

如果相册已经打开，请关闭后重新打开以刷新列表。在 World 中，点击底部素材栏右端的刷新图标。相册使用 RAM，设备重启后会清空。World 会在自身存储中保存放置材料的小型副本。

导入队列面向现有可信网络开发配置中的单台 T5。提交命令只会连接到 Mac 本机的接收端。

### 准备 World 精灵图

在本地 Python 环境中安装一次 Pillow：

```sh
python3 -m venv .venv
.venv/bin/python -m pip install Pillow pyserial
```

将生成的图像转换为透明 PNG，以便放入 T5 相册：

```sh
.venv/bin/python -m host.prepare_sprite generated/workflow-image-zd491n.jpeg generated/sprite.png
python3 -m host.import_photo generated/sprite.png
```

脚本默认输出 64 × 64 RGBA PNG，最长边不超过 64 像素，文件大小不超过 24 KiB。脚本会保留已有透明度；对于不透明输入，会移除与边缘相连的近白色背景。此启发式处理可能会残留非白色背景，或误删与边缘相连的浅色主体。导入前请检查结果。导入命令仍会使用接收端现有的 PNG 转换流程处理文件。

可以用两张本地图生成 64 × 32 动画素材。脚本会把两张图分别缩放到 32 × 32 并对齐底部，每帧最多使用 16 种颜色（含透明色）。

```sh
.venv/bin/python -m host.prepare_sprite idle-0.png generated/idle.png --second-frame idle-1.png
python3 -m host.import_photo generated/idle.png
```

如需在相同源图和设置下比较缩放滤镜，请分别生成并导入各个版本：

```sh
.venv/bin/python -m host.prepare_sprite generated/workflow-image-zd491n.jpeg generated/sprite-nearest.png --resampling nearest
.venv/bin/python -m host.prepare_sprite generated/workflow-image-zd491n.jpeg generated/sprite-box.png --resampling box
.venv/bin/python -m host.prepare_sprite generated/workflow-image-zd491n.jpeg generated/sprite-lanczos.png --resampling lanczos
python3 -m host.import_photo generated/sprite-nearest.png generated/sprite-box.png generated/sprite-lanczos.png
```

接收端确认每张图像导入后，刷新 World 材料栏并将这些版本并排放置。在设备上比较面部细节、轮廓和透明边缘；World 渲染器仍会将每张图像缩放到 32 × 32 图块。`box` 为默认滤镜，会对像素取平均；`nearest` 会保留清晰的像素边缘；`lanczos` 会应用更锐利的滤波缩放。效果因图像而异。为了便于辨认，可一次只导入并放置一个版本。

## World

在主屏幕选择 **World**，并让开发板保持水平。方向键位于左侧，**Put**、**Chat** 和 **Recall** 位于右下，**Delete** 位于右上，素材栏横跨底部。点击一个方向即可转向并尝试移动一个图块。道路可以通行，草地可放置素材。水面、建筑、围栏、树木和已放置物体都会阻挡移动。退出 World 后，屏幕会恢复原来的方向。

素材栏每页 8 格，显示可放置的 PNG 精灵图，并按角色 ID 隐藏 World 中已有的角色。拍摄的 JPEG 照片可在相册查看。选中素材后，素材格会显示金色边框。翻页或手动刷新会清除选中状态。**Put** 保存成功后，已绑定的角色会从素材栏消失，其余素材自动补位。**Recall** 将玩家面前的角色收回素材栏，收回后可以重新放置。选中尚未放置的角色后，**Delete** 删除该角色在开发板上的素材副本。面对已绑定的角色时，光标和 **Chat** 会一起高亮，点击 **Chat** 打开角色卡，再点「聊天」进入对话。

普通 PNG 物体会保留透明度，并缩放到 32 × 32 像素图块内。World 将宽 64、高不超过 32 像素且左右两半都有可见像素的 PNG 切为两帧，在地图上每 500 ms 切换一次。素材栏显示第一帧。角色卡显示独立的 64 × 64 头像，按相同节拍播放。

World 从 Flash 读取上一次成功提交的素材包。拍照或导入取得结果时，PNG 进入 RAM 相册。若 Mac 的近期素材包含有该角色，设备会尝试把对应角色合并进本地素材包。写入成功后，角色和已有的未放置素材可在重启后离线读取。Flash 空间不足时，旧包继续有效，未放置的新角色可能只在 RAM 相册中。成功放置的角色随地图存档保存，离线也能收回再放置。已有素材包里的头像和资料可离线读取，其他角色可在联机开卡时补存头像。删除会尝试提交缩小后的包。空间不足时，LittleFS 会先保存针对该角色的删除标记，后续空间允许时再回收对应的数据。素材读取失败时保留当前素材栏，地图写入失败时放置或收回操作会回退。缺少头像的角色卡会显示「头像暂不可用」。

角色卡在内存中保留原始尺寸的 8 位颜色索引和 RGBA 调色板，绘制时按行查表并放大两倍。超过 256 种颜色的 PNG 继续用 RGBA 显示。运行 `sh tests/run_portrait_benchmark.sh generated/characters/*/portrait.png` 可用 TuyaOpen 的软件渲染器对比堆占用、峰值和绘制耗时，并逐像素验证两个版本的显示结果。

每次编辑后，World 都会将布局、角色 ID 和 Sprite 帧保存到板载存储，最多支持 16 种材料。重启后，已放置的物体会从存档恢复。普通 RAM 相册素材需要重新导入。当前存档读取逻辑兼容旧档，并保留原有静态图像。旧档中出现重复角色 ID 时，恢复按地图从上到下、从左到右保留首次出现的位置。读取时保留原快照，下一次成功编辑时按原有交替机制保存当前布局。混用高色深素材时，实际容量取决于图像内容和可用存储空间。

### 在 Web 中观察 World

当前工作区的 `ENABLE_WEB_WORLD` 为 `True`，接收端会启用镜像。设为 `False` 后重启接收端可关闭。

首次启用时，在 YWYG 目录安装前端依赖，然后用原来的命令启动照片接收端。

```sh
npm ci --prefix host/world
.venv/bin/python receive_photo.py
```

如果原来使用 `--workflow-port` 和 `--chat`，继续带上这些参数。使用包含 World 同步功能的 T5 固件，保持 T5 与 Mac 在同一个可信局域网，再在 Mac 上打开 [YWYG World](http://127.0.0.1:8080/world/)。Three.js 从本机加载。

T5 启动时读取现有存档并发送布局、地形、角色像素帧。移动和转向只同步位置与朝向，放置和收回在板载保存成功后同步。Web 可以旋转视角、暂停动画，或点击场景里的素材和图鉴条目查看资料。图鉴按角色 ID 读取现有 `character.json`，无角色设定的素材仍保留原始外观。

刷新会重新读取接收端的最近快照。T5 离线时，已经收到的世界会保留在浏览器中并标为离线。接收端重启后会向 T5 请求全量快照。T5 重启或重新打开 World 时，人物按固件原有规则回到出生点。

真机验收时，在 T5 移动或转向，放置再收回一件素材，然后刷新页面、重启一次接收端。确认位置、朝向、图鉴和恢复后的布置与 T5 一致。

### 在 Mac 上验证 World 存档

先构建 T5 以生成 SDK 配置头文件。以下测试使用 SDK 的 LittleFS 模拟 64 KiB UF 分区，覆盖旧档读取、满载交替写入和损坏快照恢复。

```sh
sdk_dir=$TUYAOPEN
adapter_dir="$sdk_dir/platform/T5AI/tuyaos/tuyaos_adapter/include"
lvgl_dir="$sdk_dir/src/liblvgl/v9"
lfs_dir="$sdk_dir/src/tal_kv/littlefs"
test_dir=$(mktemp -d)
cc -Wall -Wextra -Werror -fsanitize=undefined -g -ffunction-sections -Wl,-dead_strip \
  -Isrc -Iinclude -I.build -I.build/include -I"$sdk_dir/src/common/include" \
  -I"$sdk_dir/src/common/utilities" -I"$sdk_dir/src/tal_system/include" \
  -I"$sdk_dir/src/tal_kv/include" -I"$lfs_dir" -I"$adapter_dir/utilities/include" \
  -I"$adapter_dir/flash" -I"$lvgl_dir/lvgl" -I"$lvgl_dir/conf" -DLV_CONF_INCLUDE_SIMPLE \
  tests/test_world_save.c src/world_save.c src/world_art.c src/world_materials.c "$sdk_dir/src/common/utilities/crc32i.c" \
  "$lvgl_dir/lvgl/src/libs/lodepng/lodepng.c" "$lfs_dir/lfs.c" "$lfs_dir/lfs_util.c" \
  -o "$test_dir/world-save" && "$test_dir/world-save"
```

### World 图稿

构建时，World 会从 `generated/world/` 加载本地图稿。每个图块为 32 × 32 像素。

- `grass.png` 在一行中包含八种草地变体（256 × 32）。
- `road.png` 是一张 4 × 4 图集（128 × 128），按照北、东、南、西连接位的顺序排列，位序从最低有效位到最高有效位。
- `player.png` 在一行中包含四帧（128 × 32），依次朝下、朝上、朝左和朝右。

构建还会从 `generated/world/house.png` 和 `generated/graphics/` 下的 `environment/Fences.png` 和 `objects/tree_medium.png`。World 会在现有障碍物位置裁剪并合成这些精灵图到农场场景中。周围地形仍遵循原有的移动和放置规则。

构建会将所有可用图集嵌入固件。缺少某个图集时，World 会使用内置图稿。`generated/` 中的源图集是被 Git 忽略的本地文件。

角色卡与聊天使用 `generated/T5AI_CharacterUI/` 中的素材。固件直接嵌入 `indexed/` 图像，T5 逐行解码。替换同尺寸的 PNG 后，在已安装 Pillow 的项目环境中运行 `.venv/bin/python tools/pack_character_ui.py`，随后重新构建固件。索引图保留原始颜色和透明度，每张图支持最多 16 色。 [素材布局](../generated/T5AI_CharacterUI/layout.json)

如果现有构建是在启用 PNG 支持之前生成的，请在重新构建前刷新 TuyaOpen 的生成配置：

```sh
python "$TUYAOPEN/tos.py" config set --no-save ENABLE_LVGL_LODEPNG=y
python "$TUYAOPEN/tos.py" build
```
## 拼豆工坊

启动现有照片接收端 `python3 receive_photo.py`，在同一台 Mac 上打开
[拼豆工坊](http://127.0.0.1:8080/bead-workshop/)。接收端已启动时，更新代码后按原来的命令重启即可。

可以上传或拖入本地图片，也可以点击「试拼砖路橘」用内置角色开始。从顶部下拉框可按中文名选择 YWYG 角色，也可打开「按路径读取」，填入角色 ID、`generated/characters/<角色ID>/image_1.jpeg` 的绝对路径。工坊复用角色卡的拆分逻辑，从每张可识别的四姿势图中提取最左边的姿势。点击缩略图即可切换图纸来源。只有一张原图时直接加载。旧版单角色图和无法拆分的姿势图按原图使用。角色拆分和去背景使用工作流已安装的 Pillow 和 OpenCV；上传图片的去背景在浏览器内完成。

调整宽高（各 1–160 格）、品牌色卡、最多用色（2–60 色或不限色）和抖动后，图纸会自动更新。可以缩放、逐格画或擦除、取色，点材料清单中的色号可高亮并批量替换。编辑和重新转换都可撤销、重做。导出 PNG 带网格、坐标和色号，CSV 按色号统计用量。色卡来源和许可证见[工坊说明](../host/bead_workshop/palette-credits.html)。

## 聊天

[角色聊天桥接](chat-bridge.md)使用独立的角色目录。每次请求最多携带最近十轮完整问答，超出字节预算时减少轮数。磁盘记录可能更多。语音配置见[语音工作流](voice-workflow.md)。
