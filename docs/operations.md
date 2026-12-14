# AX18 路由器性能监控

[在此 Mac 打开 Grafana](http://127.0.0.1:3308/d/ax18-router-performance/ax18-c2b7-e8b7af-e794b1-e599a8-e680a7-e883bd)

## 部署结构

- 路由器为 QWRT ARM64。静态 C 程序 `/usr/sbin/ax18-metrics` 由 `/etc/init.d/ax18-metrics` 启动，procd 管理，nice 为 10。读取内核、网卡、温度、ECM 和 overlay 统计。网络健康探测也在 AX18 上运行，最近四次中断事件保存在进程内存，详见[网络健康与内网目标配置](network-health.md)。
- 每 30 秒将 Prometheus 快照和秒级批次从 `ztkserq2ys` 的 `10.147.20.97` 发往 Mac 的 `10.147.20.205:19897/push`。使用 ZeroTier 隧道内的 HTTP，另校验来源和随机令牌。连接、发送整批和接收确认各有 2 秒截止时间。上报失败后，后续批次可补传路由器内存中仍保留的秒级样本。ZT 接口名或两端地址改变时需同步调整源码并重新部署。
- Mac 接收端使用现有 Node.js 24 的内置模块。用户登录后由 `~/Library/LaunchAgents/local.ax18.metrics.plist` 启动，运行目录为 `~/Library/Application Support/AX18 Monitor`。若移除 NVM 中的 v24.19.0，请更新 plist 中的绝对路径并重新加载。最近一次快照留在内存，秒级数据写入运行目录下的 `seconds.sqlite`。快照超过 75 秒时，Prometheus 端点仅导出上报状态。[秒级数据部署与用法](seconds.md)
- 原 Prometheus 配置为 `/Users/cavalier/Documents/Codex/2026-10-19/s/scripts/monitoring/prometheus.yml`。仅追加 job.yml 中的任务，15 秒读取一次 Mac 回环地址 `127.0.0.1:19898/metrics`。同一快照可能被抓取两次。历史数据沿用现有 15 天保留策略。原配置备份在接收端目录的 `prometheus.before`。若使用 Git 还原原项目配置，需保留新增的 job。
- Grafana 使用现有数据源 `live-studio-prometheus`，面板文件在 `~/Library/Application Support/Codex Health Grafana/dashboards/ax18-router.json`。默认最近 15 分钟，30 秒刷新。图表中 CPU 与网络速率使用 2 分钟窗口。丢包按接口分别计算。物理口、PPPoE、网桥和 ZeroTier 的统计会重叠，不能相加。硬件转发流量可能绕开网桥计数器。NSS 图展示加速连接数。
- 认证令牌在 Mac 运行目录的 `token` 及路由器的 `/etc/ax18-metrics.key`，权限 0600，未收入本包。迁移或轮换时应生成同一份新的 32 字节随机值，编码为 64 位小写十六进制，通过 SSH 安全同步并仅重启这两个新增进程。

## 构建与检查

Mac 交叉编译采用 Zig 0.14.1 自带的 musl。随包提供已部署的二进制和 SHA256SUMS。无需在路由器上安装编译环境。Python 脚本仅供在 Mac 生成面板和手工验证时使用。

```sh
make build-agent
node test-receiver.cjs
python3 verify.py live
python3 sample_stats.py
curl --noproxy '*' -fsS http://127.0.0.1:19898/metrics
ssh -p 2222 root@10.147.20.97 '/etc/init.d/ax18-metrics status; /usr/sbin/ax18-metrics --once'
```

`--once` 采集一次系统和探测样本并在终端输出，不额外推送。可跟随一个候选探测配置路径。verify.py 比对线上面板并逐条执行查询，sample_stats.py 统计最近 15 分钟的接收间隔，至少需要两个已抓取的不同快照。test-receiver.cjs 在隔离环境测试来源、令牌、格式、过期与恢复，不改系统时钟或在线服务。

## 回退顺序

1. 在路由器执行 `/etc/init.d/ax18-metrics stop` 和 `/etc/init.d/ax18-metrics disable`。如需彻底卸载，只移除上述启动文件、二进制及路由器密钥。
2. 从当前 Prometheus 配置中只移除 job.yml 所列的 ax18-router 段，保留所有其他任务。用同一项目的 `work/monitoring/bin/promtool check config` 校验当前配置文件，确认 9090 监听者是原 Prometheus 后对该进程发送 SIGHUP。检查原目标仍为 UP。切勿用旧备份覆盖后来增加的配置。
3. 在 Mac 执行 `launchctl bootout "gui/$(id -u)/local.ax18.metrics"`，移走该 LaunchAgent 的 plist、AX18 Monitor 运行目录及 ax18-router.json。保留 Grafana 其他面板、数据源及 Prometheus 历史数据。

## 诊断顺序

先核对本机接收端和 Prometheus，再按需通过 ZT 查看路由器。下面的命令仅查询状态。

```sh
launchctl print "gui/$(id -u)/local.ax18.metrics" | grep -E 'state =|pid =|last exit'
curl --noproxy '*' -fsS http://127.0.0.1:19898/metrics | grep '^ax18_'
curl --noproxy '*' -fsS -G http://127.0.0.1:9090/api/v1/query --data-urlencode 'query=up{job="ax18-router"}'
ssh -p 2222 root@10.147.20.97 'ip route get 10.147.20.205; /etc/init.d/ax18-metrics status; /etc/init.d/ax18-metrics enabled && echo enabled'
```

| 现象 | 排查重点 |
| --- | --- |
| 19898 无响应 | 检查用户登录状态、LaunchAgent、Node 路径与 token 文件权限。不要输出令牌内容 |
| 19898 可达但 fresh 为 0 | 检查 ZT 两端地址、路由接口、采集进程和两端密钥是否同步。接收端在 ZT 地址暂不可用时每 10 秒重试绑定 |
| fresh 为 1 但 Grafana 无数据 | 检查 Prometheus 目标、job 名、数据源 UID 和查询时间范围。速率查询需积累数据 |
| 只有 NSS 或温度缺失 | 查看单次采集错误与固件 debugfs、thermal 路径，检查当前型号的传感器编号 |
| 更新后整批不再上报 | 对照 [协议](metrics.md) 查看必需指标、标签、重复样本和大小限制，确认接收端已兼容新格式 |

开发时使用 [开发指南](development.md) 的 make 命令，保留首版二进制。服务恢复后会收到路由器内存中保留的近期中断事件和秒级样本。常规快照只保留最新一份。
