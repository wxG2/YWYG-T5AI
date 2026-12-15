# Working on YWYG · 参与开发

Start with [the architecture](docs/architecture.md) and [the security notes](SECURITY.md). Run the [host setup](docs/setup.md#host-build-and-optional-cloud-workflow) through the media test. No cloud identity is needed for the following checks.

```sh
python -m unittest discover -s tests
node --test tests/test_bead_pattern.mjs
python -S bead_workshop.py
```

Open the printed URL, try the sample and export a PNG and CSV. Stop the preview with Ctrl+C. The last command disables site packages to check that the local trial stays dependency-free. [Host CI](.github/workflows/host.yml) covers automated checks. Board save, flash spool and touch behavior need the SDK or hardware. See the [board test commands](docs/hardware.zh-CN.md).

| If you change… | Show that… |
| --- | --- |
| Generation or storage | A missing profile still delivers art. A failed write never publishes a partial resident. |
| Dialogue | Histories stay separate. A retry cannot append the same voice turn twice. |
| Sync | A stale pose requests a full snapshot. Board placement survives restart. |
| Workshop | Transparent cells stay empty. Color totals agree with CSV after undo. |

Keep patches focused. Include the commands run, host or board version, observed result and any untested hardware paths. Use synthetic examples. For new artwork or data, document its author, source, terms and transformations. Avoid generated outputs, local headers, serial traces and personal images. Never use a real device credential in a test.

**中文** · 提交时请写明改动目的、运行命令、实际结果和未验证的硬件路径。测试用合成样例，新增素材请附来源、作者、授权和修改说明。不要附设备密钥、私人照片或原始串口日志。
