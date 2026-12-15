# 共享内存故障迁移 Demo 使用说明

## 0. 示例环境

本文所有命令以如下四节点环境为例，实际环境不同时只替换 slot、hostname、CNA、EID 与共享内存名。

| 角色 | 主机名 | slot | 集群角色 | 在 demo 中的用途 |
| --- | --- | --- | --- | --- |
| 节点1 | computer03 | 1 | agent | 使用方：attach、跑业务、订阅事件、发起迁移 |
| 节点2 | computer01 | 2 | standby | 模式 A 的迁移目标 |
| 节点3 | computer02 | 3 | master | 迁移协调节点，不承载数据 |
| 节点6 | controller | 6 | agent | 源节点：借出并导出共享内存 |

两种模式的共同点：**源节点都是节点6，使用方都是节点1**；区别只在目标节点：

- 模式 A：节点6 导出 → 节点1 导入使用 → 迁移到节点2（未导入的第三节点）。
- 模式 B：节点6 导出 → 节点1 导入使用 → 迁移到节点1 自身（节点1 同时成为新的导出节点）。

---

## 1. 构建、前置检查与 demo 参数

| 子命令 | 作用 |
| --- | --- |
| `export` | 创建并导出共享内存 |
| `query` | 查询共享内存描述与 memid |
| `business` | attach 并持续读写校验 |
| `watch` | 订阅故障事件并触发迁移 |
| `migrate` | 直接发起迁移 |
| `cancel` | 取消迁移 |
| `fake-fault` | 伪造故障事件 |
| `cleanup` | 解除导入或删除 |

### 1.0 构建与前置检查
本仓库为演示示例代码，未默认启用安全编译加固选项，生成使用请自行评估安全风险。

依赖：`gcc`、`make`、ubse-client 开发包（`ubse/ubs_engine_mem.h`、`ubse/ubs_error.h`、`libubse-client.so`）、libxalarm 开发包（`xalarm/register_xalarm.h`、`libxalarm.so`）。

在仓库根目录执行：

```bash
cd demo/ub_migrate
make
cd build
./migrate_demo help
```

`make` 的产物是 `demo/ub_migrate/build/migrate_demo`。本文后续命令均假定当前目录为 `build/`，统一写作 `./migrate_demo`；如果从仓库根目录执行，请改为 `./demo/ub_migrate/build/migrate_demo`。清理构建产物用 `make clean`。多节点场景下，每个节点都需要该二进制：可在各节点分别 `make`，或把 `build/migrate_demo` 拷贝到各节点同一相对目录。

前置检查：

- 各参与节点 `systemctl is-active ubse xalarmd` 均为 `active`。
- `ubsectl display cluster` 能看到节点1、节点2、节点6，slot 与 §0 一致。
- 节点6 的 `/proc/sentry_remote_reporter/cna`、`eid`、`panic` 已配置。
- 节点1、节点2、节点6 的 `/sys/bus/ub/ub_feature` 具备所需共享内存能力位。
- 创建或 attach 之后，对应节点出现 `/dev/obmm_shmdev<memid>`。

详细核对命令见 §2。

### 1.1 通用约定

```text
migrate_demo <子命令> [选项]
```

- 所有子命令都支持 `-h` / `--help`，`migrate_demo help` 列出全部子命令。
- 日志格式：`HH:MM:SS.mmm LEVEL 消息`，时间为本地时间，毫秒精度。
- 返回码：

| 返回码 | 含义 |
| --- | --- |
| 0 | 成功（迁移状态为 `SUCCESS`，且 `ubs_mem_shm_get` 复核 `export_slot` 与目标一致） |
| 1 | 参数、权限、创建、查询等失败 |
| 2 | 迁移进入 `FAILED` |
| 3 | 迁移被取消（`CANCELED`） |
| 4 | `migrate_get` 报成功但账本复核不一致 |
| 5 | 轮询迁移状态超时 |

### 1.2 `export`：借出并导出共享内存

```text
migrate_demo export -n <名字> -s <大小> (-l <slot> | -p <slot>) -r <slot,slot,...> [-c] [-d]
```

| 选项 | 必填 | 默认 | 说明 |
| --- | --- | --- | --- |
| `-n, --name` | 否 | `migrate_demo_shm` | 共享内存名，≤64 字节，字符集 `[A-Za-z0-9.:_-]` |
| `-s, --size` | 否 | `64M` | 支持 `4M`、`64M`、`1G` 等写法，最小 4MiB |
| `-l, --lender <slot>` | 二选一 | 无 | 显式指定借出节点，走 `ubs_mem_shm_create_with_lender` |
| `-p, --provider <slot>` | 二选一 | 无 | 候选提供方，走 `ubs_mem_shm_create`；**迁移场景当前底层需求待修复，不要使用provider** |
| `-r, --region` | 是 | 无 | 使用范围，单个参数内用逗号拼接，例如 `1,2,6`，不能有空格 |
| `-c, --cacheable` | 否 | NC | 强制使用 cacheable（CC）模式；不指定时默认 NC（数据库场景要求的远端 NC），返回 41 自动回退 CC 重试 |
| `-d, --delete-on-exit` | 否 | 保留 | 进程退出时删除资源；默认保留，需手工 `cleanup` |

### 1.3 `query`：查询共享内存描述

```text
migrate_demo query -n <名字>
```

打印 `export_node`、`mem_size`、`unit_size`、`mem_stage`，以及本节点视角的 `import_desc`（`node_slot`、`memid_cnt`、`memids[]`、`mem_stage`）。`memid_cnt` 与 `memids[]` 是迁移的分块粒度；`import_desc[].node_slot` 是模式 B 的 `--dst-slot` 来源。

### 1.4 `business`：attach 并持续读写

```text
migrate_demo business -n <名字> [-c | --nc] [--wait <秒>] [--stall-ms <毫秒>]
```

| 选项 | 默认 | 说明 |
| --- | --- | --- |
| `-n, --name` | `migrate_demo_shm` | 共享内存名 |
| `-c, --cacheable` | 开（默认） | 按 CC 映射（数据库场景要求的本地 CC）；open/mmap 失败时自动换 NC 重试 |
| `--nc` | 关 | 按 NC 映射；open/mmap 失败时自动换 CC 重试 |
| `--wait` | 30 | attach 重试总时长（秒） |
| `--stall-ms` | 20 | 单次访问超过该值记录一条 `STALL` |

流程：attach → 对每个 memid 打开 `/dev/obmm_shmdev<memid>` 并 `mmap` 一次 → seal 全量写读校验 → 循环“只读校验 + 写后校验” → 每 2 秒 `ubs_mem_shm_get` 观察导出节点 → `Ctrl-C` 后全量校验并打印 `RESULT`。

### 1.5 `watch`：订阅故障事件并触发迁移

```text
migrate_demo watch -n <名字> --dst-slot <slot> [--src-slot <slot>] [--src-cna <cna>] [--src-eid <eid>] \
                   [--window <秒>] [--skip-xalarm] [--cancel-at <STATE>] [--poll-ms <毫秒>] [--migrate-timeout <秒>]
```

| 选项 | 默认 | 说明 |
| --- | --- | --- |
| `-n, --name` | `migrate_demo_shm` | 共享内存名 |
| `--dst-slot` | 必填 | 迁移目标 slot |
| `--src-slot` | 0 | 要求当前导出节点等于该值才迁移；0 表示不校验 |
| `--src-cna` | 0 | 只接受该 CNA 的事件；0 表示不按 CNA 过滤 |
| `--src-eid` | 空 | 只接受 payload 中包含该 EID 的事件（子串匹配） |
| `--window` | 900 | 等待事件的最长时间（秒）；0 表示不设上限 |
| `--skip-xalarm` | 关 | 不订阅，直接发起迁移 |
| `--cancel-at` | 无 | 观察到指定状态时调用 cancel，取值 `INIT`/`EXPORTING` |
| `--poll-ms` | 200 | `migrate_get` 轮询间隔 |
| `--migrate-timeout` | 120 | 迁移轮询总超时（秒） |

订阅的事件：`1007`（Panic）、`1009`（内核重启）。收到事件后先按 `--src-cna`/`--src-eid` 校验来源，再用 `ubs_mem_shm_get` 复核当前导出节点是否等于 `--src-slot`，通过后调用 `ubs_mem_shm_migrate` 并轮询 `ubs_mem_shm_migrate_get`。

`watch` 是前台阻塞命令：订阅后停留在当前会话等待事件；检测到匹配事件后在同一会话直接打印迁移状态，成功时打印 `迁移速度：X.XXX GB/s（字节数 / 秒数，从触发迁移到迁移成功）`。速度以发起 `ubs_mem_shm_migrate` 的时刻为计时起点、以轮询到 `SUCCESS` 的时刻为终点，字节数取迁移描述的 `total_size`（为 0 时回退共享内存描述的 `mem_size`），单位 GB/s（1 GB 按 10^9 字节计）；成功判定之后对 `ubs_mem_shm_get` 的账本复核不计入耗时。迁移轮询超过 120 秒（`--migrate-timeout 120`，可调整）会打印 `轮询超时（120s）` 并以退出码 5 结束。

### 1.6 `migrate`：直接发起迁移（不订阅事件）

```text
migrate_demo migrate -n <名字> --dst-slot <slot> [--cancel-at <STATE>] [--poll-ms <毫秒>] [--migrate-timeout <秒>]
```

参数含义与 `watch` 相同，用于已经确认故障、不需要事件驱动的场景。

### 1.7 `cancel`：取消迁移

```text
migrate_demo cancel -n <名字>
```

仅在 `INIT`、`EXPORTING` 阶段有效；已进入 `DATA_COPYING` 返回 `1043`。命令会轮询到 `CANCELED` 才返回 0。

### 1.8 `fake-fault`：伪造故障事件

```text
migrate_demo fake-fault [--cna <cna>] [--eid <eid>] [--event 1007|1009]
```

在本地 xalarm 总线上上报一条事件，payload 形如 `<msgid>_{cna:<cna>,eid:<eid>}`。xalarm 是节点内总线，因此必须在**运行 watch 的节点**（节点1）执行；`--cna`/`--eid` 要与 `watch` 的过滤值一致，真实 panic 场景下必须等于源节点实际值。

### 1.9 `cleanup`：解除导入或删除

```text
migrate_demo cleanup -n <名字> [--detach | --delete]
```

| 选项 | 说明 |
| --- | --- |
| `--detach` | 解除本节点导入；不带参数时默认此项 |
| `--delete` | 标记删除，等所有 attach 解除后真正释放 |

顺序固定为“先所有使用方 `--detach`，再在迁移后的导出节点 `--delete`”。

---

## 2. 环境与现场值核对

以下命令按节点执行，用于确认后续步骤的前提。

### 2.1 节点角色与 slot

```bash
# 任一台
ubsectl display cluster
# 输出 node 列形如 computer03(1)、controller(6)，括号内为 slot

# 各节点本机视角
ubsectl display node
```

### 2.2 CNA 及 UVB 通信配置

```bash
# 各节点
cat /proc/sentry_remote_reporter/cna
```

关闭 URMA 通信：

```bash
# 各节点
sentryctl set sentry_remote_reporter --urma_comm=off
```

设置各节点的 UVB 对端 CNA：

```bash
# 各节点设置其余节点的 CNA，以示例 4 节点为例
# 其中 cnaN 为节点N 的 CNA 数值，取自各节点的 /proc/sentry_remote_reporter/cna
# 节点1
sentryctl set sentry_uvb_comm --server_cna="cna2;cna3;cna6"
# 节点2
sentryctl set sentry_uvb_comm --server_cna="cna1;cna3;cna6"
# 节点3
sentryctl set sentry_uvb_comm --server_cna="cna1;cna2;cna6"
# 节点6
sentryctl set sentry_uvb_comm --server_cna="cna1;cna2;cna3"
```

### 2.3 共享内存能力位

```bash
# 节点1、节点2、节点6 都执行
cat /sys/bus/ub/ub_feature
```

低 4 位含义：bit0 借用 NC、bit1 借用 CC、bit2 共享 NC、bit3 共享 CC。`0xf` 表示四种能力齐全；只有共享 CC 时创建要加 `--cacheable`。

### 2.4 组件与版本

```bash
# 所有参与节点
systemctl is-active ubse xalarmd
rpm -q ubs-engine ubs-engine-client-libs
sha256sum /usr/bin/ubse /usr/lib64/libubse-client.so
```

master 与数据节点的 `ubse` 必须是同一套支持迁移的构建，否则会出现 `10208` 或长时间 `Waiting for response`。

### 2.5 设备节点

```bash
# 各节点
ls -l /dev/obmm_shmdev*
```

创建/attach 之前没有对应设备节点，之后应出现 `/dev/obmm_shmdev<memid>`。

---

## 3. 模式 A：节点6 导出 → 节点1 使用 → 迁移到节点2

### A-1 节点6：导出（后台）

```bash
# 节点6
nohup ./migrate_demo export \
  --name demo_shm --size 64M --lender 6 --region 1,2,6 \
  > export.log 2>&1 &
echo $! > export.pid
sleep 3
tail -n 30 export.log
```

期望：

```text
create: name=demo_shm size=64M lender=指定（create_with_lender） region=1,2,6
shm: name=demo_shm size=64M unit_size=... export_slot=6 host=<节点6> stage=EXIST
导出资源已就绪（ubs_mem_shm_get 复核：stage=EXIST，export_slot=6），进程保持运行；Ctrl-C 结束（资源保留）
```

核对（节点6）：

```bash
# 共享内存账本：name / type / borrow_node / lend_node / lend_numa / lend_size / status / handle
ubsectl display memory -t borrow_detail -bt share -n demo_shm

# 设备
ls -l /dev/obmm_shmdev*
```

`borrow_detail` 中应出现 `name=demo_shm`、`type=share`、`lend_node=<节点6>`、`lend_size=64`（单位 MB，单 NUMA 时为 64，多 NUMA 时按 NUMA 分行）、`status=done`（导出完成，导出中为 `exporting`）。此时尚未 attach，`borrow_node` 为空。

### A-2 节点1：确认可见并 attach（后台）

```bash
# 节点1
./migrate_demo query --name demo_shm
nohup ./migrate_demo business --name demo_shm > business.log 2>&1 &
echo $! > business.pid
sleep 3
tail -n 30 business.log
```

期望：

```text
shm: name=demo_shm size=64M ... export_slot=6 ...
attach 成功：export_slot=6 import_node=1 memid_cnt=N unit_size=...
SEAL 完成：pages=... size=64M 用时=...ms mismatch=0
业务循环开始：每轮每块 1 页只读校验 + 1 页写后校验；stall 阈值=20ms；duration=...
```

核对（节点1）：

```bash
# 共享内存账本：此时 lend_node 为节点6、borrow_node 为节点1、handle 为 memid 列表
ubsectl display memory -t borrow_detail -bt share -n demo_shm

# 设备：应出现与 memid 对应的节点
ls -l /dev/obmm_shmdev*

# 设备类型
cat /sys/devices/obmm/obmm_shmdev<memid>/backend_type
```

### A-3 节点1：前台订阅并等待（占用当前终端）

```bash
# 节点1：直接前台运行，不要加 nohup，也不要重定向；保持这个终端
./migrate_demo watch \
  --name demo_shm --dst-slot 2 --src-slot 6 \
  --src-cna 123 --window 900 --migrate-timeout 120
```

期望：`已订阅 xalarm 事件 1007(Panic)/1009(KernelReboot)，等待节点6 的故障事件 ...`，然后停留在等待状态（前台阻塞，Ctrl-C 退出）。

可选的取消演练命令，与上面的正常订阅命令二选一，不要同时运行两个 `watch`：

```bash
# 节点1：订阅后仍由事件触发迁移，观察到 EXPORTING 时自动取消
./migrate_demo watch \
  --name demo_shm --dst-slot 2 --src-slot 6 \
  --src-cna 123 --window 900 --migrate-timeout 120 \
  --cancel-at EXPORTING --poll-ms 20
```

先订阅事件，收到事件后发起迁移，再在同一进程内轮询状态；观察到 `EXPORTING` 时调用 `ubs_mem_shm_migrate_cancel`。取消演练结束后如需继续正常迁移，需要重新运行上面的普通 `watch` 命令并重新触发 A-4。

取消窗口说明：

- 单独执行 `./migrate_demo cancel -n demo_shm` ，可取消窗口是受理到 `DATA_COPYING` 之间的间隔，128MB 实测约 211ms。另起进程还要加上启动、连接和一次 RPC 的时间，人工操作很难稳定命中，只适合脚本精确计时。
- 模式 A 的目标节点未导入：`EXPORTING` 阶段目标节点要导出全部块，取消窗口随块数近似线性增长；128MiB 一块约 0.2s，块数越多窗口越大。
- 模式 B 的目标节点已导入：首块 `begin_export` 完成后就关闭取消窗口，不等待全部块，窗口基本不随总块数增长，仍在 0.2s 量级。
- `INIT` 窗口极短，实测约 2ms；`--cancel-at INIT` 基本抓不到，取消失败时迁移会继续。取消演练使用 `EXPORTING`，不要使用 `INIT`。

核对（另开一个终端，节点1）：

```bash
ps -ef | grep migrate_demo | grep watch
ss -xlp 2>/dev/null | grep xalarm
```

### A-4 节点1：另开终端触发故障事件

```bash
# 节点1：在另一个终端执行，不要占用 A-3 的终端
./migrate_demo fake-fault --cna 123 --eid 0:0:0:0:0:0:0:6 --event 1007
```

### A-5 节点1：在 A-3 的终端直接观察迁移

watch 检测到事件后自动发起迁移，并在同一会话按 `--poll-ms` 打印状态，不需要 `tail` 日志文件。期望：

```text
EVENT id=1007 ... payload=..._{cna:123,eid:0:0:0:0:0:0:0:6}
FAULT_EVENT msgid=... cna=123 eid=0:0:0:0:0:0:0:6
FAULT_CONFIRMED：事件来源=节点6，允许把 demo_shm 迁到节点2
ubs_mem_shm_migrate(demo_shm, dst_slot=2) 受理成功，master 异步执行
state=INIT(0) migrated=0/N total=64.0 MiB src=6 dst=2 elapsed=0.0s
state=EXPORTING(1) ...
state=DATA_COPYING(2) migrated=k/N ...
state=FINISHING(3) ...
state=SUCCESS(4) ...
MIGRATE SUCCESS（migrate_get: state=SUCCESS；ubs_mem_shm_get: export_slot=2 host=<节点2>）
迁移速度：X.XXX GB/s（67108864 字节 / Y.YYY 秒，从触发迁移到迁移成功）
耗时 Y.Ys；业务侧无需重新 mmap，请查看 business 的 BACKEND_MOVED / FULL_VERIFY
```

迁移轮询超过 120 秒（`--migrate-timeout 120`，可调整）会打印 `轮询超时（120s）` 并以退出码 5 结束。速度按字节数除以从发起迁移到轮询到 `SUCCESS` 的耗时计算，单位 GB/s（1 GB 按 10^9 字节计）。

`business.log` 出现 `BACKEND_MOVED export_slot=6 -> 2（原 VA 不变，映射未重建）`。

核对（迁移确实发生，而不只是日志）：

```bash
# 任一节点：共享内存记录的 lend_node 应从 6 变为 2，lend_size 与 handle 不变
ubsectl display memory -t borrow_detail -bt share -n demo_shm

# 迁移刚结束时可能同时看到 lend_node 为 6 和 2 的两条记录（账本仍在收敛），稍后重查

# 节点1：设备节点不变，仍是同一块内存
ls -l /dev/obmm_shmdev*
cat /sys/devices/obmm/obmm_shmdev<memid>/backend_type

# 节点3（master）：迁移受理与收敛日志
grep -E "migrate|Accept|PrepareMigrateExport|AllocateNewExport|Converge" /var/log/ubse/ubse.log | tail -n 20

# 节点3（master）：调度链日志
grep -E "FilterChain|ScheduleBorrow|TopoReachability" /var/log/ubse/ubse_mem_scheduler.log | tail -n 20
```

### A-6 节点1：停止业务并全量校验

```bash
# 节点1
kill -INT $(cat business.pid)
sleep 2
tail -n 80 business.log | grep -E "BACKEND_MOVED|FULL_VERIFY|RESULT|VA 首地址|导出节点"
```

期望：

```text
BACKEND_MOVED export_slot=6 -> 2（原 VA 不变，映射未重建）
FULL_VERIFY pages=... bad=0
RESULT: PASS —— 数据一致性校验通过（checks=..., mismatch=0）；导出节点状态来自 ubs_mem_shm_get，本次已观测到后端切换
导出节点: 6 -> 2（已观测到迁移）；VA 首地址=0x... 未变化
```

### A-7 清理

```bash
# 节点1：解除导入
./migrate_demo cleanup --name demo_shm --detach

# 节点2：删除（迁移后导出已落到节点2）
./migrate_demo cleanup --name demo_shm --delete

# 节点6：停止 export 常驻进程
kill $(cat export.pid) 2>/dev/null

# 节点1：watch 在迁移结束后已自行退出，无需 kill
```

核对（节点2、节点1）：

```bash
ubsectl display memory -t borrow_detail -bt share -n demo_shm   # 期望为空
ls -l /dev/obmm_shmdev*                                          # 对应设备消失
```

---

## 4. 模式 B：节点6 借出 → 节点1 使用 → 迁移到节点1 自身

模式 B 只需要节点6 与节点1。节点1 必须先 attach，master 才会把目标判定为导入节点（`IMPORT_NODE`）。

与模式 A 的差异：

| 项目 | 模式 A | 模式 B |
| --- | --- | --- |
| export `--region` | `1,2,6` | `1,6` |
| `watch --dst-slot` | `2` | `1` |
| 迁移后导出节点 | 节点2 | 节点1 |
| `cleanup --delete` 所在节点 | 节点2 | 节点1 |
| 迁移后 `borrow_detail` | `lend_node` 6 → 2 | `lend_node` 6 → 1，`borrow_node` 仍为 1 |

未列出的步骤按模式 A 对应步骤执行，只替换目标 slot 和预期导出节点。

### B-1 节点6：导出（差异：region 1,6）

```bash
# 节点6
nohup ./migrate_demo export \
  --name demo_shm --size 64M --lender 6 --region 1,6 \
  > export.log 2>&1 &
echo $! > export.pid
sleep 3
tail -n 3 export.log
```

期望：`create: name=demo_shm size=64M lender=指定（create_with_lender） region=1,6`、`shm: ... export_slot=6 host=<节点6> stage=EXIST`。核对命令同 A-1。

### B-2 节点1：attach 并确认导入视角（同 A-2）

按 A-2 执行 `query` 和 `business`。受理前确认：

- `shm: ... export_slot=6 ...`
- `import[0]: node_slot=1 memid_cnt=N stage=EXIST`
- `memid_cnt` 等于节点6 导出侧块数，且每块 `memId != 0`

不满足时迁移受理返回 `1043`。

### B-3 节点1：订阅并触发（差异：`--dst-slot 1`）

```bash
# 终端1：前台保持，不要加 nohup，不要重定向
./migrate_demo watch \
  --name demo_shm --dst-slot 1 --src-slot 6 \
  --src-cna 123 --window 900 --migrate-timeout 120
```

```bash
# 终端2：另开终端上报故障
./migrate_demo fake-fault --cna 123 --eid 0:0:0:0:0:0:0:6 --event 1007
```

订阅、等待和事件确认行为同 A-3/A-4。

### B-4 节点1：观察迁移（差异：目标节点1）

watch 输出结构同 A-5，以下字段不同：

```text
FAULT_CONFIRMED：事件来源=节点6，允许把 demo_shm 迁到节点1
ubs_mem_shm_migrate(demo_shm, dst_slot=1) 受理成功，master 异步执行
state=INIT(0) ... src=6 dst=1 ...
...
MIGRATE SUCCESS（... export_slot=1 host=<节点1>）
```

`business.log` 出现 `BACKEND_MOVED export_slot=6 -> 1（原 VA 不变，映射未重建）`。

核对（节点1、节点3）：

```bash
# 任一节点：lend_node 从 6 变为 1，borrow_node 仍为 1
ubsectl display memory -t borrow_detail -bt share -n demo_shm

# 迁移刚结束时可能同时看到 lend_node 为 6 和 1 的两条记录（账本仍在收敛），稍后重查

# 节点1：设备节点不变
ls -l /dev/obmm_shmdev*
cat /sys/devices/obmm/obmm_shmdev<memid>/backend_type

# 节点3（master）：迁移日志
grep -E "migrate|Accept|PrepareMappedExport|BeginExport|EndExport" /var/log/ubse/ubse.log | tail -n 20
```

### B-5 节点1：停止业务并全量校验（同 A-6）

按 A-6 执行。期望：

```text
BACKEND_MOVED export_slot=6 -> 1（原 VA 不变，映射未重建）
FULL_VERIFY pages=... bad=0
RESULT: PASS —— 数据一致性校验通过（checks=...，mismatch=0）；导出节点状态来自 ubs_mem_shm_get，本次已观测到后端切换
导出节点: 6 -> 1（已观测到迁移）；VA 首地址=0x... 未变化
```

### B-6 清理（差异：节点1 detach 后再 delete）

```bash
# 节点1：先解除导入，再删除（迁移后导出也在节点1）
./migrate_demo cleanup --name demo_shm --detach
./migrate_demo cleanup --name demo_shm --delete

# 节点1：watch 已退出；停止 business 残留进程
kill -INT $(cat business.pid) 2>/dev/null

# 节点6：停止 export 残留进程
kill $(cat export.pid) 2>/dev/null
```

核对（节点1）：`borrow_detail -bt share -n demo_shm` 无输出、对应 `/dev/obmm_shmdev*` 消失。

## 5. 迁移限制

迁移只复制仍存在的源导出对象和源内存。源导出对象一旦丢失，迁移无法进行，重新选主也不能恢复数据。

1. **源导出不能丢。** 源节点整机故障、导出对象被删除，或 master 与源节点同时故障时，源数据/账本不可得，迁移不能进行；迁移必须赶在源节点复位/下电之前完成。master 重启或换主后迁移会话也会丢失，不会自动续跑，需要重新发起。
2. **目标节点受限。** 目标必须存在、`WORKING`、不同于当前导出节点，且有足够容量；模式 B 的目标必须先 attach 且导入布局完整。不满足返回 `1013`/`1043`。
3. **取消窗口。** 仅 `INIT`/`EXPORTING` 可取消，`DATA_COPYING` 及之后返回 `1043`；窗口约 0.2s。
4. **其他。** 需要 `mem.shm.migrate` 权限；demo 默认 120s 超时，大容量可能先超时但迁移未必失败；只支持共享内存借用（share），使用 `--lender`，单次最多 4096 个块。

---

## 6. 编程指南：迁移接口对接

迁移共享内存的导出对象从当前借出节点迁到另一个节点，使用方的名称、虚拟地址（VA）和导入设备 `memId` 保持不变，后端由底层在线切换，业务不需要 detach、重新 attach 或 `mmap`。

迁移不绑定故障场景：节点计划内升级或下线、容量与拓扑调整、负载均衡、故障规避都可以调用同一套接口，何时发起、选择哪个目标由调用方决定。本 demo 的 xalarm 订阅只是触发方式之一。调用可在任一部署了 ubse-client 的节点发起，请求由 master 处理。

### 6.1 接口与流程

```c
int32_t ubs_mem_shm_migrate(const char *name, uint32_t target_slot_id);
int32_t ubs_mem_shm_migrate_get(const char *name, ubs_mem_shm_migrate_desc_t **desc);
int32_t ubs_mem_shm_migrate_cancel(const char *name);
```

1. 选择目标 slot。
2. 受理：`ubs_mem_shm_migrate(name, dst_slot)` 返回 0 表示会话已建立，由 master 异步执行；同名已有非终态会话时返回 1042。
3. 轮询：`ubs_mem_shm_migrate_get` 读到终态，`migrated_memids`/`total_memids` 为整块进度。
4. 收尾：`SUCCESS` 后可按需调用 `ubs_mem_shm_get` 复核 `export_node`。

`migrate_get` 返回的 `desc` 由接口分配，调用方 `free`；无会话返回 1007，主备倒换对账期间返回 1045。受理成功后不要反复调用 `migrate` 试探进度。

### 6.2 受理返回码

| 返回码 | 含义 | 处理 |
| --- | --- | --- |
| 0 | 已受理 | 轮询 |
| 1042 | 同 name 存在非终态会话 | 不重复受理，直接轮询；`desc->dst_slot_id` 可确认现有会话的目标 |
| 1043 | 预检不通过：导出状态、目标节点或导入布局不满足 | 修正条件后重新受理 |
| 1044 | 存在重建限制，禁止继续使用或再次迁移 | detach、delete 后重建 |
| 1045 | master 主备倒换后对账采集中 | 唯一可原样重试的返回码，1s 间隔、上限 30s |
| 1007 | 共享内存或源导出对象不存在 | 不重试 |
| 1013 | 目标节点导出调度失败 | 更换目标或释放资源 |
| 1003、30 | 属主或接口权限校验不通过 | 配置 `allowedUsers` 或角色权限 |
| 41 | master 的 libobmm 不支持迁移切换 | 升级组件 |
| 1 | 参数非法 | 修正参数 |

只有 0 与 1042 存在可轮询会话；IPC 失败（20、21、22）可重试一次。

### 6.3 示例

头文件为 `<ubse/ubs_engine_mem.h>`、`<ubse/ubs_error.h>`，链接 `-lubse-client`。以下为受理并等待终态的最小实现：

```c
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include <ubse/ubs_engine_mem.h>
#include <ubse/ubs_error.h>

/* 返回 0 成功，2 失败，3 已取消，5 本地等待超时，-1 受理失败 */
static int migrate_and_wait(const char *name, uint32_t dst_slot)
{
    int32_t ret = ubs_mem_shm_migrate(name, dst_slot);
    if (ret != UBS_SUCCESS && ret != UBS_ENGINE_ERR_MIGRATE_IN_PROGRESS) {
        return -1;                                 /* 按 §6.2 处理 */
    }

    /* 50ms 一轮，最多等待 120s；超时只结束本地等待，迁移可能仍在继续 */
    for (int i = 0; i < 2400; i++) {
        ubs_mem_shm_migrate_desc_t *desc = NULL;
        int32_t st;

        ret = ubs_mem_shm_migrate_get(name, &desc);
        if (ret == UBS_SUCCESS && desc != NULL) {
            st = (int32_t)desc->state;
            printf("state=%d %u/%u\n", st, desc->migrated_memids, desc->total_memids);
            if (st == UBS_MEM_MIGRATE_STATE_FAILED) {
                printf("error_code=%d msg=%s\n", desc->error_code, desc->error_msg);
            }
            free(desc);
            if (st >= UBS_MEM_MIGRATE_STATE_SUCCESS) {  /* 4/5/6 均为终态 */
                return st == UBS_MEM_MIGRATE_STATE_SUCCESS ? 0
                       : (st == UBS_MEM_MIGRATE_STATE_FAILED ? 2 : 3);
            }
        } else {
            printf("migrate_get ret=%d\n", ret);
        }
        usleep(50000);
    }
    return 5;
}
```

`migrate_get` 成功返回的 `desc` 由接口分配，调用方必须 `free`；返回非 0（例如 1007、1045）不代表迁移失败，示例继续轮询。终态后停止轮询即可，无需删除会话。示例每轮打印一次状态，实际可按状态或进度变化打印。

`INIT`(0) → `EXPORTING`(1) → `DATA_COPYING`(2) → `FINISHING`(3)，终态为 `SUCCESS`(4)、`FAILED`(5)、`CANCELED`(6)；失败或取消时已完成的块保留。

### 6.4 取消与复核

```c
/* 取消：仅 INIT/EXPORTING 阶段有效；返回 0 表示已受理，仍需轮询到 CANCELED 或 FAILED */
int32_t cr = ubs_mem_shm_migrate_cancel(name);
printf("cancel ret=%d\n", cr);

/* 复核：SUCCESS 后查询账本，确认导出节点已切换到目标 slot */
ubs_mem_shm_desc_t *sd = NULL;
if (ubs_mem_shm_get(name, &sd) == UBS_SUCCESS && sd != NULL) {
    printf("export_slot=%u\n", sd->export_node.slot_id);
    free(sd);
}
```

取消返回 `1045` 可稍后重试，返回 `1007` 表示已无会话。完整实现（重试、速度统计、账本复核）见 `src/migrate_demo.c` 的 `run_migration`。
