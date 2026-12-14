# 开发指南

[项目首页](../README.md) · [协议与指标](metrics.md) · [运行路径和回退](operations.md)

## 本地工具链

已验证的环境为 macOS、Zig 0.14.1、Node.js 24.19.0、Python 3、make 和 plutil。Node.js 接收端及 Python 辅助脚本只依赖各自标准库，无需安装 npm 或 pip 依赖。路由器用 procd 启动 ARM64 静态二进制。网络探测调用现有的 BusyBox ping、curl、ubus、ip、uci 和 ZeroTier CLI。

在项目根目录执行。Makefile 优先使用本次工作区中已有的 Zig，其次从 PATH 查找。可显式传入编译器路径。

```sh
make check
make build-agent
# 移动项目后如果 Zig 不在 PATH，可使用以下形式
# make build-agent ZIG=/absolute/path/to/zig
file build/ax18-metrics
shasum -a 256 build/ax18-metrics
```

目标为 `aarch64-linux-musl`、`cortex_a53`，编译参数见 [Makefile](../Makefile)。首次部署产物的 SHA-256 为 `8f400fdc1bd23978d3e87714be44e6c2bb08e9fc82b8ad216299a06ef1d5c15f`。修改代码后应记录新哈希。编译缓存位于 build 下，编译器本身不在版本库中。

## 代码如何运行

1. `agent.c` 中的 `collect()` 清空快照，依次读取系统、各核、网卡、温度、NSS、CPU 频率和闪存数据。使用固定大小缓冲区。单项读取失败时尽量保留其他数据，溢出则丢弃整批。
2. `main()` 启动后立即采集，后续按单调时钟的绝对时间调度。错过的周期不会集中补发。`push()` 先绑定 ZT 网卡与源地址，随后连接固定的 Mac 地址。密钥仅在进程启动时读入。
3. `network_probe.c` 的两个线程分别执行 3 秒链路采样和 10 秒 DNS、HTTPS 等检测。`second_sample.c` 使用长驻 ICMP 套接字每秒发两个探测，并读取 WAN 计数器。3 秒 IPv4 统计复用秒级线程的最近结果。
4. `receiver.cjs` 的 `validate()` 检查指标名、标签和数值，使用本地元数据重建 HELP 与 TYPE。`second-store.cjs` 将秒级行存入 SQLite。接收端重启会清空快照和推送计数，已经写入 Prometheus 和 SQLite 的历史可以继续查询。
5. `dashboard.py` 生成固定 UID 的经典 Grafana JSON。只修改生成器后运行 `make dashboard`，再同时提交生成器和更新的 JSON。该命令覆盖工作区 JSON，不改变运行中的 Grafana。

## 新增一个指标

以增加单值内核统计为例，先确定数据源、单位、类型、读取成本与缺失时的行为。

- 在 C 端选择现有采集函数，或增加新函数并在 `collect()` 调用。单值用 `gauge()`，累计计数用 `header()` 与 `emit()`。每次读取后关闭文件，保持单线程，不写历史。
- 同步更新接收端的 `help`、`gauges` 或 `series`。当前 TYPE 根据 `_total` 后缀生成。标签值应为有限集合，不添加用户、IP、连接 ID 等动态标签。未知样本会导致整批拒绝。
- 在 `test-receiver.cjs` 增加合法和非法场景。将新版本 `--once` 输出检查后更新 `docs/example.prom`，再更新指标字典。若修改了 HELP 文本，接收端和样本需同步。
- 在 `dashboard.py` 使用 `m()` 或 `rate()` 限定 `job="ax18-router"`。计数器先求速率再汇总。执行 `make dashboard`、`make check` 和 `make build-agent`。

## 验证与发布

| 命令 | 验证范围 |
| --- | --- |
| `make check` | 接收端语法、模拟来源和令牌、超时恢复、样本往返、启动脚本语法、plist 校验，以及面板可重建性 |
| `make build-agent` | 严格编译，输出文件类型及 SHA-256 |
| `make build-probe-test` | 交叉编译状态回放测试。将 `build/test-network-probe` 放在 AX18 临时目录运行，可复现失败确认、恢复、HTTPS 分阶段和 DNS 响应校验 |
| `python3 verify.py` | 通过现有 Grafana 数据源逐条执行工作区面板的即时查询 |
| `make check-live` | 对比在线面板的查询表达式，验证返回值，并统计最近 15 分钟内的快照间隔 |

首次启动需等至少两次不同快照被抓取。速率图建议等待约两分钟。线上检查依赖本机 3308 和 9090 可用。必要查询遇到空结果会失败。未配置的 LAN、尚无事件或暂时没有成功样本的可选序列可以为空。查询失败时先核对链路和相应接口。离线测试没有覆盖真实设备读数。

发布变更前保留旧版二进制、接收脚本和面板。先在路由器临时目录校验哈希并执行候选程序的 `--once`，确认采集错误为 0。若新增指标，先上线兼容新旧格式的接收端，再更新采集器，最后更新面板，降低整批快照被拒绝的风险。每次只处理涉及的组件。部署后运行 `make check-live`，检查原任务和 AX18 任务均为 UP。回退时先恢复旧采集器，再恢复接收端和面板。

## Git 工作流

```sh
git status --short --branch
git switch -c feature/metric-update
# 修改后按需重新生成面板并运行测试
make check
git diff --check
git diff --stat
```

按实际修改选择文件暂存，提交前检查 `git diff --cached`。新版二进制留在 build 目录，令牌只在两端各自的运行目录中保管。Prometheus 主配置属于另一个工作区，本仓库只跟踪 [job.yml](../job.yml) 片段。Git 回退与运行环境回退需要分别处理。
