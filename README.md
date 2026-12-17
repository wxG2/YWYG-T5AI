[![YWYG — You Want? You Get! A cat goes from a pocket-sized world to a bead pattern.](docs/assets/ywyg.svg)](#demo--75-seconds-on-the-bench)

<div align="center">

**English** · [简体中文](README.zh-CN.md)　／　[Watch demo](#demo--75-seconds-on-the-bench) · **[Open Bead Workshop](https://wxg2.github.io/YWYG-T5AI/)** · [Try it](#try-it-without-a-board) · [T5AI setup](docs/setup.md) · [Roadmap](#roadmap)

</div>

# YWYG · You Want? You Get!

**Photograph something you love. Give it a home in a tiny town.**

In the hardware demo, a tabby called Hugao goes from a camera photo to a pixel resident with a story. Pick Hugao in the browser, edit the pattern, and you can make the same cat out of beads.

YWYG is an experimental camera game for the **Tuya T5AI**. The board runs the world. A companion computer prepares sprites and keeps a separate conversation history for each resident. A configured Tuya workflow supplies generation and dialogue.

> **Hardware prototype.** Try the workshop online or offline below. The full camera experience requires your own board and cloud configuration. [Component licenses](THIRD_PARTY.md) · [Network and privacy](SECURITY.md)

## Demo · 75 seconds on the bench

https://github.com/user-attachments/assets/9dacc1f5-1e93-4766-ac29-691eddf533c7

| Time | What to look for |
| --- | --- |
| 00:00 | A tissue pack and a plush charm become two different residents. |
| 00:08 | Two-frame idle poses, touchscreen placement and a profile with a backstory. |
| 00:27 | A spoken birthday question. Then a second resident recalls “Xiaoming” from the previous turn. |
| 00:44 | Follow Hugao from the original photo to the profile, workshop, printable grid and finished beadwork. |

[Follow the demo in English or Chinese →](docs/demo.md) The recording is edited for time. It shows short conversational recall. Autonomous residents are a research goal.

## Try it without a board

**[Open Bead Workshop →](https://wxg2.github.io/YWYG-T5AI/)**　Try the pixel cat or import a photo. Edit individual beads, then download a PNG pattern and a CSV shopping list. No sign-in or install required. Your images stay in your browser.

[![An orange cat on the bead grid with palette and export controls](docs/assets/workshop.png)](https://wxg2.github.io/YWYG-T5AI/)

### Run offline

From the repository root, with Python 3.11+ and a modern browser, run

```sh
python3 bead_workshop.py
```

1. Open the **127.0.0.1** link printed in your terminal. The port changes each run.
2. Choose **试拼砖路橘** (try the sample) or **导入图片** (import an image). The offline UI is in Chinese.
3. Change the grid size, erase a cell and undo. Choose **下载 PNG 图纸** for the pattern or **导出用量 CSV** for bead counts.

The preview uses the Python standard library and local browser processing. No account, model, camera or existing character library is needed. Stop with Ctrl+C.

**Have a T5AI?** [Start with a single JPEG](docs/setup.md), then add the read-only browser mirror or the experimental cloud path. The complete demo requires an activated device and a compatible workflow you configure yourself.

## How a resident works

[Firmware](src/) · [Companion apps](host/) · [Tests](tests/) · [Build tools](tools/)

```mermaid
flowchart LR
  T[T5AI camera] -->|JPEG| H[Host receiver]
  H -->|optional| A[Tuya workflow]
  A -->|images and profile| H
  H -->|sprite and ID| W[T5AI World]
  W -->|snapshot and pose| V[Browser mirror]
  H -->|local bundle| B[Bead Workshop]
  W <-->|profile and recent turns| C[Host chat bridge]
  C <-->|text| A
  W <-->|direct voice| A
```

| Layer | Where to explore |
| --- | --- |
| **Capture** | [Photo spool](src/photo_spool.c) queues JPEGs across disconnections. The [receiver](receive_photo.py) acknowledges storage separately from generation. |
| **Identity** | A named profile binds the [sprite](host/sprite_preprocess.py), portrait and history to a [local ID](host/character_store.py). A picture can still arrive without an identity. |
| **World** | [Device saves](src/world_save.c) own placement on a 15 × 10 map. [Three.js](host/world/diorama.mjs) renders a read-only [mirror](host/world_web.py). |
| **Conversation** | The [bridge](host/chat_bridge.py) selects up to ten complete turns within byte limits. [Voice](src/voice_chat.c) uses the board's audio path. |
| **Craft** | The [pattern engine](host/bead_workshop/pattern.mjs) matches a palette, limits colors and counts beads. The [renderer](host/bead_workshop/render.mjs) exports the result. |

[Architecture, failure cases and data formats](docs/architecture.md) · [Setup and troubleshooting](docs/setup.md) · [Tests and contributing](CONTRIBUTING.md)

## Roadmap

**Working in the prototype** · Capture, saved placement, illustrated profiles, short-context conversations and editable bead patterns. Voice and generation were demonstrated with a configured setup.

**Experimental** · Device provisioning, direct voice, BLE integration and browser mirroring need independent reproduction across SDK versions and networks.

**Next tasks**

- [ ] Reproduce firmware from a pinned public SDK and document the BLE integration.
- [ ] Add a redistributable offline character bundle and a recorded workflow fixture.
- [ ] Authenticate device traffic and require certificate verification across the cloud path.
- [ ] Add English controls throughout the studio and workshop.

**Research question** · Could three objects look after a plant while the player is away? The first experiment would give them one drop of water and keep a record of who saw, promised and actually delivered it. Long-term episodic memory, agent cooperation and unattended world updates are future work.

## License and attribution

YWYG uses the [Apache License 2.0](LICENSE) for its original source code. It builds on [TuyaOpen](https://github.com/tuya/TuyaOpen) and [Agentic Kit](https://github.com/tuya/agentic-kit). Third-party components retain their [own licenses and notices](THIRD_PARTY.md). The code license does not cover photos, recordings, artwork or palette data.

Bring your own device credentials and cloud workflow. Start with the [configuration templates](docs/setup.md#board-and-receiver) and keep your settings local.
