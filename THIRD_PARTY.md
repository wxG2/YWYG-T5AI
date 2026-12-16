# Component inventory · 组件与授权

YWYG's original source code uses [Apache 2.0](LICENSE). Keep upstream copyright notices, attribution and applicable license texts with redistributed components. The license for source code does not grant access to a device, cloud account or deployed workflow.

## Host sources

The [Agentic Kit licensing exception](https://github.com/tuya/agentic-kit#许可证) covers its proprietary `modules/rtc-client/` package. YWYG includes [`rtc-tcp-client`](host/workflow_client/sdk/modules/rtc-tcp-client) and does not bundle that proprietary package or `libstm.a`.

The [public Agentic Kit tree](https://github.com/tuya/agentic-kit/tree/00a307c68792d6de23a553714010ea13fdf70525) provides a reference for the files below. Counts are matching Git blobs in this checkout, not claims that the entire upstream projects are bundled.

| Local component | Upstream and evidence | Terms to retain |
| --- | --- | --- |
| [SDK subset](host/workflow_client/sdk) | 53 matching files, including regional endpoint definitions | [Apache 2.0](host/workflow_client/sdk/LICENSE) |
| [Workflow client](host/workflow_client/src) | Three headers match the [POSIX example](https://github.com/tuya/agentic-kit/tree/00a307c68792d6de23a553714010ea13fdf70525/examples/posix/ai/rtc-tcp-client). The C entry point differs. | Preserve upstream attribution and mark changes. Review local modifications independently. |
| [cJSON](host/workflow_client/third_party/cJSON/LICENSE) | [fb16e5cf](https://github.com/DaveGamble/cJSON/tree/fb16e5cf358798aabb049655975cde8427101056), 161 files | MIT |
| [coreHTTP](host/workflow_client/third_party/coreHTTP/LICENSE) and [coreMQTT](host/workflow_client/third_party/coreMQTT/LICENSE) | [281a624f](https://github.com/FreeRTOS/coreHTTP/tree/281a624f09c83ff221bd1823e51954ca59e535b3), 155 files and [2beef047](https://github.com/FreeRTOS/coreMQTT/tree/2beef04725328923e05e576b884212d53ec97af7), 198 files | MIT |
| [llhttp](host/workflow_client/third_party/coreHTTP/source/dependency/3rdparty/llhttp/LICENSE) | [4fce8cac](https://github.com/nodejs/llhttp/tree/4fce8cac9433aa4728428bb3b26880d32ad05c88), 12 files | Keep both license files |
| [Mbed TLS](host/workflow_client/third_party/mbedtls/LICENSE) and [framework](host/workflow_client/third_party/mbedtls/framework/LICENSE) | [2f2b202f](https://github.com/Mbed-TLS/mbedtls/tree/2f2b202f8e72ef01aa0b743ef9df2abb0a3527d9), 859 files and [80a0ea93](https://github.com/Mbed-TLS/mbedtls-framework/tree/80a0ea93f0215bcd9030734904b4b54fb8306f07), 1,080 files | Apache 2.0 OR GPL 2.0 or later. Observe individual file notices, including nested dependencies. |

The framework contains cryptographic test fixtures, including private-key examples. Their upstream matches distinguish them from device credentials. Never use them for a real device. [Three.js 0.180.0](host/world/package-lock.json) is installed separately under MIT. [Python dependencies](requirements.txt) are installed separately. Review wheel contents and transitive notices before bundling an environment.

## Board, data and media

| Material | Evidence and release action |
| --- | --- |
| TuyaOpen | [Public SDK license](https://github.com/tuya/TuyaOpen/blob/master/LICENSE). Check the selected platform, binaries, patch provenance and BLE changes. Cloud use and trademarks have separate terms. |
| QR reader | [quirc ISC notice](third_party/quirc/LICENSE) must accompany copies. |
| Fonts and character data | Retain [Noto Sans SC](third_party/noto-sans-sc/OFL.txt), [Source Han Sans](third_party/source-han-sans/OFL.txt) and [Unicode](third_party/source-han-sans/UNICODE-LICENSE.txt) notices. Verify subset naming, reserved names and icon sources before binary release. |
| Palettes | [Source notes](host/bead_workshop/palette-credits.html) and [beadcolors MIT](host/bead_workshop/beadcolors-MIT.txt). MakeBead compilation uses [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/). Retain source links and transformation notes. Review underlying tables separately. The Artkal M table is excluded. |
| Artwork and recordings | This source edition uses replacement board UI graphics and a pixel cat example. The demo is hosted separately as a GitHub attachment. The source license does not grant rights to the footage, photos, voices, generated characters or music in the video. |

**中文** · YWYG 原创源代码采用 Apache 2.0。第三方代码和数据沿用各自条款。这里使用的是 `rtc-tcp-client`，未包含 Agentic Kit 单列的专有 `rtc-client` 模块。设备激活与云端服务需自行配置。
