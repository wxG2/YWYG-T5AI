# YWYG 三人小镇 · P0a

在 YWYG 根目录用 Python 3.11+ 运行。只用标准库，无需激活虚拟环境、联网、启动 Ollama 或连接 T5。

```sh
python3 -m world_runtime demo
```

这条命令用[固定输入](scenarios.py)快进一个世界日，保存到 `generated/world_runtime/` 下的新 SQLite 文件，关闭后再以只读方式打开并校验。每次新建独立世界。也可以自己给新存档命名，已有文件不会被覆盖。

```sh
python3 -m world_runtime demo --db generated/world_runtime/day1.sqlite3
python3 -m world_runtime replay generated/world_runtime/day1.sqlite3
python3 -m world_runtime replay generated/world_runtime/day1.sqlite3 --as lamp
python3 -m world_runtime replay generated/world_runtime/day1.sqlite3 --as bear
python3 -m world_runtime replay generated/world_runtime/day1.sqlite3 --as cup --events
```

若直接从这段命令开始，先运行 `mkdir -p generated/world_runtime`。重复查看用 `replay`。默认视角适合核账，`--events` 额外显示移动、阻塞、休息等逐条原始事件。

## 跟着第一滴水走

| 世界分钟 | 固定测试中的事实 | 检查重点 |
|---|---|---|
| 40–41 | 小灯向杯杯请求送水，杯杯接受 | 约定还未履行，双方尚未持水 |
| 42 | 两人按同一批次的提交次序取水，杯杯取得 d1，棉熊收到 OUT_OF_STOCK | 失败不扣体力。换序会改变谁先拿到水 |
| 43 | 杯杯把 d1 交给小灯，约定 help 凭 deliver 履行 | 此时还没浇花 |
| 84 | 小灯在花盆旁消耗 d1 | 交付与浇花是两条独立记录 |
| 480、511 | 水源补给，棉熊取得 d2 并浇花 | `--as bear` 能看到这些行动和先前的失败，看不到 help；`--as lamp` 看不到 d2 |
| 1440 | 四次衰减前有三次湿润，长出一片叶 | 初始 1 滴，加 3 次补给，最终水源 2、手中 0、已消耗 2 |

这段协作由输入指定。P0a 验证位置、时间、资源、约定和回放。它没有让模型选择搭档或生成台词。角色视角从已核对的事件中筛出本人动作、收到的请求和交付、相关约定通知，没有推断旁观者知道什么。它方便本地调试，持有数据库的用户仍能看全记录。

## 使用手头的角色与地图

只想换名字和身份时，选择 `generated/characters/` 下的三个不同角色目录名，依次替换下面的 ID。三个角色沿用演示地图和固定分工。

```sh
python3 -m world_runtime demo --cards id_a id_b id_c
```

如果[原接收器](../docs/setup.md)已在可信网络运行，且收到过 T5 完整同步，可以导入一份静态副本。快照可能包含精灵图片，请保存在本机的忽略目录。确认地图时间和来源，掉线后镜像可能仍保留之前的布局。

```sh
mkdir -p generated/world_runtime
curl -fsS --noproxy '*' http://127.0.0.1:8080/world/state -o generated/world_runtime/map.json
python3 -m world_runtime demo --snapshot generated/world_runtime/map.json
```

地图中有超过三个带身份的角色时，用 `--cards id_a id_b id_c` 选三人。其余占位保留为障碍。静态副本只读有效本地包的 ID 和姓名，不读照片、主人聊天或系统提示。虚拟水源和花盆可在副本上换位，放不下时会报错。导入任意地图默认只派三人去水源尝试取水，避免把演示地图的固定路线套到新地图上。没有写回设备或连接模型。

## 改输入，观察后果

把下面的内容另存为 `generated/world_runtime/try.json`，运行 `python3 -m world_runtime demo --input generated/world_runtime/try.json --events`。两个人从同一初态走到水源，这次棉熊先取水。

```json
[
  {"at": 0, "commands": [
    {"id": "trip1", "actor": "cup", "kind": "move_to", "cell": 94},
    {"id": "trip2", "actor": "bear", "kind": "move_to", "cell": 80}
  ]},
  {"at": 42, "commands": [
    {"id": "first", "actor": "bear", "kind": "collect"},
    {"id": "second", "actor": "cup", "kind": "collect"}
  ]}
]
```

- 格号从左上角 0 开始，按行计算为 `15 * y + x`。每一步 5 分钟。四邻移动时先处理等待较久者，同分按种子、分钟和角色 ID 排序，禁止同格和对穿。设施旁的可走格才可工作。
- 每批 `at` 为递增的整数世界分钟，同一分钟的命令放在一起。每人每分钟至多一次行动，空数组只推进时间。CLI 单文件上限 1 MiB，时间范围为 0 到 525600 分钟。请只用可信的本地输入和存档。
- 每个命令都有 `id`、`actor`、`kind`。移动用 `move_to + cell`。请求用 `ask + to + task`，任务为 `give` 或 `water`，有效期 180 分钟。答复用 `accept/decline + promise`，其中 `promise` 是请求 ID。交付用 `give + to`，需要接收者发起并经交付者接受的送水约定。另有 `collect`、`water`、`rest`、`wait`。
- 同一命令 ID 和相同参数重试，返回原回执。同键异参整批拒绝。每批的输入、事件、回执与检查点在同一事务提交。单文件保存一个世界，日志中含所选角色的名字和 ID。不要公开个人存档。

## 验收

```sh
python3 -B -m unittest discover -s tests -p 'test_runtime*.py'
python3 -B -m world_runtime.check
```

[规则](engine.py)只通过事件改状态。[存档](journal.py)逐批比较事件重建、原始输入重算和检查点的 SHA-256。[独立核账](audit.py)再按事件检查站位、物权、距离、约定和履约凭据。校验用于发现不一致，不提供抗恶意改库的签名。

2026-12-27 在 Mac 的 Python 3.13.3 下，23 项小镇测试通过。SQLite 内存批测用 0–99 号种子各走 30 世界日，首日统一演示，其后打乱角色次序和目的地。共取水 3200 次、浇花 3074 次、履约 100 次。另测 10000 条随机命令，其中 7885 条被拒。两组共 200 个世界全部通过逐批哈希比对、随机检查点恢复和独立核账。履约来自固定演示，不能当作自主合作率。

磁盘测试覆盖关闭重开、重投、写入失败回滚和篡改检测。导图测试用合成 YWG1 包通过真实 WorldMirror 解码。没有实测实体 T5、强杀恢复或无人值守长跑。
