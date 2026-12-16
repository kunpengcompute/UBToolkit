# 故障注入与事件上报

本文介绍如何注入五类故障，并通过 `fault_subscriber` 订阅事件，验证 sysSentry（xalarmd）的上报结果。

| 故障类型 | 注入方式 | 预期事件ID |
| --- | --- | --- |
| OOM | 内存压力程序触发内核 OOM killer | 1005 |
| linkdown | UB 故障注错工具 dcat_ub | 1016 |
| power off | BMC 界面点击下电 | 1003 |
| panic | `echo c > /proc/sysrq-trigger` | 1007 |
| kernel reboot | `reboot` 触发重启 | 1009 |

其中 panic 和 kernel reboot 为跨节点事件，会携带故障节点的 eid、cna 信息。

## 前置条件

### 安装 sysSentry

1. 加载内核态驱动

   ```bash
   modprobe cis
   modprobe sentry_reporter
   modprobe sentry_remote_reporter
   ```

2. 安装 sysSentry、消息上报插件及相关库

   ```bash
   yum install -y sysSentry-{version}
   yum install -y libxalarm-{version}
   yum install -y sentry_msg_monitor-{version}
   ```

   当前 version 为 `1.0.3-55.oe2403sp3`。

3. 启动相关服务

   ```bash
   systemctl start xalarmd
   systemctl start sysSentry
   ```

4. 确认插件已运行

   ```bash
   sentryctl list
   ```

   返回信息中应包含 `period: ['sentry_msg_monitor', 'RUNNING']`。

### BIOS 版本

linkdown 故障上报依赖 IMP 组件支持，需要将 BIOS 升级到 **12.19**，并使用带转接卡的 UB 机器测试。

## 编译与部署

### 安装开发依赖

```bash
yum install -y libxalarm-devel-{version}
```

### 编译

> **说明**：本仓库为演示示例代码，未按生产发布标准完成完整的安全编译加固与验证（当前 `Makefile` 仅启用基础的栈保护、`FORTIFY_SOURCE`、PIE 与 RELRO/`BIND_NOW`），生产使用请自行评估安全风险。

进入本文档所在目录（即 `UBToolkit/demo/fault_subscriber`）后执行 `make`，会一次生成三个可执行文件：

```bash
cd UBToolkit/demo/fault_subscriber
make
```

- `fault_subscriber_blocking`：阻塞式订阅
- `fault_subscriber_callback`：回调式订阅
- `oom_injector`：OOM 故障注入

也可以只编译单个目标，例如 `make fault_subscriber_callback`。

### 一键安装为 sysSentry 插件

需以 root 运行，脚本会自动 `make`、安装二进制、写入任务配置并启动任务：

```bash
chmod +x install.sh
./install.sh              # 默认安装阻塞式（blocking）
./install.sh callback     # 安装回调式
./install.sh --no-build   # 跳过 make，使用已编译的二进制
./install.sh --uninstall  # 停止并移除插件
```

安装脚本会依次执行：`make` → 安装二进制到 `/usr/bin/fault_subscriber` → 写入 `/etc/sysSentry/tasks/fault_subscriber.mod` → `sentryctl reload/start`。若已有任务在运行，脚本会先停止它。

### 切换订阅方式

阻塞式与回调式之间切换，重新执行安装脚本即可：

```bash
./install.sh callback   # 阻塞式 -> 回调式
./install.sh blocking   # 回调式 -> 阻塞式
```

已经编译过、无需重新编译时，追加 `--no-build`：

```bash
./install.sh callback --no-build
```

也可以手动先停止再切换：

```bash
sentryctl stop fault_subscriber
./install.sh callback
```

### 手动配置（可选）

不使用安装脚本时，也可以按下面的步骤手动部署。插件配置文件内容如下：

```bash
cat /etc/sysSentry/tasks/fault_subscriber.mod
[common]
enabled=yes
task_start=/usr/bin/fault_subscriber
task_stop=kill $pid
type=period
interval=10
onstart=no
conflict=down
```

加载、启动与停止插件：

```bash
sentryctl reload fault_subscriber   # 与 mod 文件名保持一致
sentryctl start fault_subscriber
sentryctl stop fault_subscriber
```

### 清理

```bash
chmod +x clean.sh
./clean.sh                # 停止并移除插件、删除二进制、执行 make clean
./clean.sh --build-only   # 只清理编译产物
./clean.sh --logs         # 额外删除事件日志
```

## 前期准备

### 跨节点建链

#### URMA建链

建议安装并启用 ubse 服务，该服务会自动完成 URMA 建链。

> 使用 URMA 通信时，要求 BIOS 中 AdvancedMenu → UBConfiguration → UbConfigMode 设置为 config1 或 config3

#### UVB建链

以两节点为例，所有节点都要执行。服务器重启后需重新建链。

1、获取节点的cna信息

```bash
cat /proc/sentry_remote_reporter/cna
```

2、设置 UVB 通信的 cna，以在节点 1 上设置为例

```bash
sentryctl set sentry_uvb_comm --server_cna="{节点2的cna}"
```

3、确认 UVB 通信已建立：执行如下命令，预期显示其他节点的 cna

```bash
cat /proc/sentry_uvb_comm/server_cna
```

> - 使用UVB通信测试的时候建议执行`sentryctl set sentry_remote_reporter --urma_comm=off`关闭URMA通信，因为ubse服务会自动执行URMA建链。
> - UVB通信不依赖UbConfigMode

### 开启事件上报（回调式执行）

回调式不会自动开启事件上报，需要手动开启。

```bash
echo on > /proc/sentry_reporter/oom
echo on > /proc/sentry_reporter/power_off
echo on > /proc/sentry_reporter/link_event
echo on > /proc/sentry_remote_reporter/kernel_reboot
echo on > /proc/sentry_remote_reporter/panic
```

## 故障注入

执行故障注入前，请先确保 `fault_subscriber` 已运行（可通过 `sentryctl list` 确认）。

事件详情可以在对应节点的`/var/log/sysSentry/fault_subscriber_events.log`中查看。

### 本节点事件

#### OOM 故障注入

OOM 故障需要将可用内存维持在较低水平：先通过预留大页快速降低服务器内存，再由程序批量 `malloc` 申请内存触发。

1. 预留大页。以 2T 服务器为例，只保留 60G 给程序 `malloc` 触发 OOM。在 2M 大页下，需要预留 `(2*1024*1024 - 60*1024) / 2 = 1017856` 个大页：

   ```bash
   echo 1017856 > /proc/sys/vm/nr_hugepages
   ```

2. 查看空闲内存，预期剩余约 60G：

   ```bash
   free -h
   ```

3. 使用 `oom_injector` 注入约 70G（`--mb 70000`）内存触发 OOM：

   ```bash
   export FAULT_INJECTOR_ENABLE=1

   ./oom_injector --global --yes \
       --mb 70000 \
       --hold 300
   ```

预期 `fault_subscriber` 收到 1005 事件。

#### linkdown 注入

linkdown 使用 UB 故障注错工具 `dcat_ub`。

1. 安装驱动：

   ```bash
   insmod dcat_ub.ko
   ```

2. 获取当前 CPU 间互联拓扑信息：

   ```bash
   ubsectl display topo -t cpu
   ```

   记录当前机器的 socket 和 port，下文以 socket 0、port 1 为例。

3. 使用 `dcat_ub` 注入故障：

   ```bash
   ./dcat_ub link --socket 0 --port 1 --error link_down
   ```

4. 再次查看拓扑信息，若对应的 link 已查不到，说明注入成功：

   ```bash
   ubsectl display topo -t cpu
   ```

5. 恢复 link：

   ```bash
   ./dcat_ub link --socket 0 --port 1 --error ~link_down
   ```

预期注入故障时 `fault_subscriber` 收到 1016 事件。

#### power off 注入

直接在 BMC 界面点击下电即可。注意：不要使用强制下电，强制下电不会上报事件。

预期点击下电后 `fault_subscriber` 收到 1003 事件。

### 跨节点事件

- eid 可通过 `urma_admin show` 获取
- cna 可通过 `cat /proc/sentry_remote_reporter/cna` 获取

#### panic 注入

在节点 A 执行以下命令：

```bash
# 1. 确保 SysRq 功能已启用（通常默认为 1）
echo 1 > /proc/sys/kernel/sysrq

# 2. 强制 oops 升级为 panic（避免只冻结而不崩溃）
echo 1 > /proc/sys/kernel/panic_on_oops

# 3. 触发 panic
echo c > /proc/sysrq-trigger
```

预期其他节点会收到 1007 事件，并携带节点 A 的 eid 和 cna 信息。

若使用 UVB 通信，确认 cna 正确即可。

#### reboot 注入

在节点 A 执行 `reboot` 即可触发。

预期其他节点会收到 1009 事件，并携带节点 A 的 eid 和 cna 信息。

若使用 UVB 通信，确认 cna 正确即可。
