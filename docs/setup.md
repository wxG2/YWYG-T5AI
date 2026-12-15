[YWYG](../README.md) / [中文操作手册](hardware.zh-CN.md)

# Run YWYG in stages

Use the repository root for each command. The reference host is macOS. The standalone preview and the full receiver are separate servers. Read the [network limits](../SECURITY.md) before connecting a board.

| Goal | What you need | Success signal |
| --- | --- | --- |
| Make a pattern | Python 3.11+, modern browser | [Local workshop](../README.md#try-it-without-a-board) exports PNG or CSV |
| Receive photos | T5AI with camera and touch LCD, Python, isolated 2.4 GHz LAN | JPEG in `photos/` |
| View the town | World-sync firmware, Node 22 and npm | A placement appears on the local mirror |
| Generate and chat | Compatible activated device, USB data connection, C client, your own cloud workflow | A named bundle and a reply |

## Board and receiver

1. Install [TuyaOpen](https://github.com/tuya/TuyaOpen) and its T5AI toolchain. This directory is a TuyaOpen app. Set `TUYAOPEN` to the absolute SDK directory in your shell. Keep Git available for the [KV patch](../patches/tuyaopen-kv-psram.patch).
2. Run `cp -n include/camera_wifi_config.example.h include/camera_wifi_config.h`. Replace the example address with the host's LAN IPv4 address. Set the SSID and password in the private header. Keep port 8080.
3. For optional Smart Life QR activation, also copy `include/camera_pairing_config.example.h` to `include/camera_pairing_config.h` without overwriting an existing file. Use your own product and unused device authorization. QR provisioning supplies Wi-Fi credentials in this mode.
4. Check [app_default.config](../app_default.config) against your LCD, camera and audio hardware. The [build](../CMakeLists.txt) expects the SDK targets `tal_kv` and `tuya_cloud_service`. It patches a build-local KV source copy and sets a BLE manager macro for an experimental standalone BLE test. A stock SDK may ignore that macro. A compatible public firmware revision has yet to be reproduced. Stop on a patch mismatch or conflicting BLE initialization.

In a dedicated shell, run the firmware build from this app directory.

```sh
source "$TUYAOPEN/export.sh"
python "$TUYAOPEN/tos.py" build
```

Back up board data and verify the target and serial port before flashing. Set `T5_PORT` to your board's port, then use `python "$TUYAOPEN/tos.py" flash -p "${T5_PORT:?set T5_PORT}"`. Close any serial monitor.

In a second shell, start the host. Install Three.js first if using the mirror.

```sh
npm ci --prefix host/world --ignore-scripts
python3 receive_photo.py
```

With the board on the same isolated network, take a photo and check `photos/`. A local health check, `curl -I http://127.0.0.1:8080/photo`, should report `X-Photo-Protocol: 1`. Visit [World](http://127.0.0.1:8080/world/) on the receiver computer. Missing assets or an offline board can leave the view empty.

## Host build and optional cloud workflow

Use Python 3.11, a C compiler, CMake 3.20+ and Git. Use a new environment if the checkout moved. The Python dependencies include the mbedTLS code generators.

```sh
python3 -m venv .venv
source .venv/bin/activate
python -m pip install -r requirements.txt
cmake -S host/workflow_client -B host/workflow_client/build
cmake --build host/workflow_client/build --target workflow_variables_demo workflow_media_test -j 4
host/workflow_client/build/workflow_media_test
```

The media test uses synthetic events. It does not activate a device. Configure a workflow on a product you control. The image branch must return complete image data and a JSON profile with a nonempty `name` for a bound resident. The chat branch uses `CHARACTER_BG` and `HISTORY` as strings and `USER_TEXT` for the question. Voice also needs speech recognition and audio output. The deployed workflow from the recording is not included.

For isolated diagnostics only, the serial path requires a debug build with `CAMERA_DEBUG_CREDENTIAL_EXPORT` enabled in the private pairing header. Anyone with serial access can then read the device secrets. Remove that definition and reflash after testing. For direct voice, copy the chat example to `include/chat_config.h`, configure `CHAT_BRIDGE_TOKEN` and set the same fresh value in the host process environment as `YWYG_VOICE_TOKEN`. The host does not automatically load a dotenv file.

Stop the plain receiver before starting the combined service. Check your service region, which defaults to AY. Only proceed with disposable test credentials and nonpersonal data after reviewing [TLS limitations](../SECURITY.md).

```sh
python receive_photo.py --workflow-port "${T5_PORT:?set T5_PORT}" --chat
```

[Photo studio](http://127.0.0.1:8080/photo-to-world/) and [workshop](http://127.0.0.1:8080/bead-workshop/) are local browser pages. Uploads can trigger billed requests. To test with your own art without invoking image generation, use a plain receiver and `python -m host.import_photo path/to/image.png` in another activated shell.

## Troubleshooting

| Symptom | Check |
| --- | --- |
| Preview works but the board cannot connect | Start the full receiver. Check the LAN IP, firewall and client isolation. |
| Capture succeeds but there is no resident | Check workflow mode, image delivery and the named profile. A receipt alone only proves storage. |
| A role has a card but no voice | Check the two matching voice tokens, activated product, microphone, ASR and TTS outputs. |
| Mirror scripts return 404 | Install the locked dependency in `host/world`. Check `ENABLE_WEB_WORLD` in the receiver. |
| mbedTLS cannot import a generator | Activate the environment before configuring CMake and check its cached Python interpreter. |
