# 推送协议与指标字典

[首页](../README.md) · [一份完整的路由器样本](example.prom)

## 请求与接收

| 方向 | 地址 | 行为 |
| --- | --- | --- |
| 路由器 → Mac | `POST http://10.147.20.205:19897/push` | 每 30 秒通过 ZT 发送一份完整快照 |
| Prometheus → Mac 接收端 | `GET http://127.0.0.1:19898/metrics` | 每 15 秒抓取，超时 3 秒，job 为 `ax18-router` |

发送端绑定 `ztkserq2ys` 和 `10.147.20.97`，接收端只允许该来源及正确的 Bearer 令牌。HTTP 传输依赖 ZeroTier 隧道加密，应用层未另设 TLS。请求需要 Content-Length。正文含 Prometheus 0.0.4 快照和可选的 `# AX18_SECOND` 秒级行。接收端限制 1 至 49,152 字节。C 端缓冲区需预留末尾空字符，实际正文最多 49,151 字节。

Prometheus 样本各占一行，键与值之间为一个空格。值为非负十进制数，整数部分最多 24 位，小数最多 12 位，不含时间戳。接收端丢弃传入的 HELP 和 TYPE 并自行重建。必需项为 `router_uptime_seconds` 与 `router_collector_errors`。标签名、顺序和取值需符合接收端白名单，重复序列或未知字段会使整批失效。失败不会覆盖上一份有效快照。

秒级行依次携带 Unix 秒、两个公网 RTT（微秒）、WAN 计数采样间隔（毫秒）、接收和发送字节、接收和发送丢弃、接收和发送错误。接收端将这些行写入 SQLite，Prometheus 端点继续输出快照。[秒级监控与存储](seconds.md)

| HTTP 状态 | 接收端含义 |
| --- | --- |
| 204 | 已存入秒级样本并用本批数据替换内存快照 |
| 400 | 样本无效、必需指标缺失或正文长度不匹配 |
| 403 | 来源或令牌不匹配 |
| 404 | 端点或方法不匹配 |
| 413 | 未提供有效正文长度或大小超限 |
| 503 | SQLite 写入失败，发送端保留未确认的秒级数据等待重传 |

## 路由器侧

[初次部署样本](example.prom)含 27 个指标族、120 条时间序列。下表使用 `*` 简写同组指标，具体名称见样本。带 `_total` 后缀的是累计计数器，其他为当前值。接口或硬件读数不可用时，样本数可能减少。

| 指标 | 来源与单位 | 维度及解释 |
| --- | --- | --- |
| `router_uptime_seconds` | /proc/uptime，秒 | 开机时长 |
| `node_load1`、`node_load5`、`node_load15` | /proc/loadavg | 1、5、15 分钟平均负载 |
| `node_cpu_seconds_total` | /proc/stat，秒 | cpu 0–3，每核 8 种 mode，当前固件每秒 100 ticks |
| `router_cpu_frequency_hertz` | cpufreq，Hz | cpu 0–3，内核 kHz 值乘 1000 |
| `router_memory_*_bytes` | /proc/meminfo，字节 | total、available、slab_unreclaimable，最后一项已包含在已用内存中 |
| `router_overlay_*_bytes` | /overlay 的 statvfs，字节 | size 和 avail，表示可写文件系统 |
| `router_thermal_zone_temperature_celsius` | /sys/class/thermal，℃ | zone 0–6，毫摄氏度转摄氏度 |
| `node_network_receive_*_total`、`node_network_transmit_*_total` | /proc/net/dev | 每个 device 含 bytes、packets、errs、drop，分接收和发送 |
| `node_nf_conntrack_entries`、`node_nf_conntrack_entries_limit` | netfilter，条 | 已用连接跟踪项与上限 |
| `router_nss_accelerated_connections` | ECM debugfs，条 | family 为 ipv4 或 ipv6 |
| `router_nss_transport_accelerated_connections` | ECM debugfs，条 | 按 family 及 protocol 区分 tcp、udp |
| `router_nss_pending_accelerations` | ECM debugfs，条 | 各地址族待加速连接数 |
| `router_collector_errors` | 次 | 本批读取或解析异常数，每轮归零，不记录网络发送失败 |
| `router_collector_duration_seconds` | 秒 | 单次读取和格式化耗时，不含网络传输 |

设备标签固定为 eth0–eth3、br-lan、pppoe-wan、zerotier。不要跨接口累加计算 WAN 带宽。不同层会重复记录同一流量，硬件转发也可能绕过网桥计数。NSS 当前连接数不能直接换算为加速带宽。

## 路由器网络健康

各探测全部在 AX18 执行。标签使用有限的检测项和目标名，地址由 AX18 本地配置，详见[网络健康与内网目标配置](network-health.md)。

| 指标族 | 含义 |
| --- | --- |
| `router_net_state{check}` | 0 中断、1 正常、2 等待连续失败确认、3 探测结果未知。未配置的 LAN 检测无序列 |
| `router_net_lan_configured`、`router_net_config_errors` | LAN 目标是否已配置、配置文件无效条数 |
| `router_net_link_up{link}` | WAN 物理链路、光猫管理地址、IPv4 默认路由、IPv6 默认路由与委派前缀 |
| `router_net_ping_*` | 每目标最近 60 秒有效样本数、丢包比例、RTT 中位数、最高 RTT 和相邻成功样本最大变化。耗时均为秒 |
| `router_net_https_stage{target}` | 0 成功、1 DNS、2 TCP、3 TLS、4 HTTP、5 探测器自身异常 |
| `router_net_https_status_code{target}`、`router_net_https_phase_seconds{target,phase}` | 已收到的 HTTP 状态码与已完成的阶段耗时 |
| `router_net_dns_status{resolver,type}` | 0 成功、1 超时或不可达、2 错误响应、3 缺少相应记录、4 探测器自身异常 |
| `router_net_dns_rcode{resolver,type}`、`router_net_dns_duration_seconds{resolver,type}` | 已收到的 DNS 应答码与耗时 |
| `router_net_outages_total{check}`、`router_net_outage_*{check,slot}` | 本次进程运行确认的中断数，以及最近四次的开始时间、恢复时间和持续秒数。slot 0 最新，恢复时间 0 表示尚未观测到恢复 |
| `router_net_pppoe_reconnects_total`、`router_net_pppoe_uptime_seconds` | 本次进程观察到的重复拨号次数、当前 netifd PPPoE 会话时长 |
| `router_net_zerotier_peer_mode`、`router_net_zerotier_peer_latency_seconds` | 已配置对端的状态和延迟估计。0 无路径、1 直连、2 中继 |
| `router_net_last_push_success_timestamp_seconds` | AX18 上一次收到接收端确认的时间。Mac 本地接收时间由 `ax18_last_push_timestamp_seconds` 提供 |

## Mac 侧

| 指标 | 含义 |
| --- | --- |
| `ax18_pushes_total` | 本次接收进程启动以来成功接收的快照数 |
| `ax18_last_push_timestamp_seconds` | 最近一次成功接收时 Mac 的 Unix 时间，单位为秒 |
| `ax18_push_interval_seconds` | 最近两次成功接收的时间差，首批为 0 |
| `ax18_snapshot_fresh` | 最近接收时间距今 0 至 75 秒时为 1，否则为 0 |

无有效快照或过期时，只提供上述四项。Prometheus 的 `up` 表示它能否抓取接收端。判断路由器上报应同时检查 `up`、新鲜度和最近接收时间。由于抓取比推送快，连续两次抓取可能相同。统计上报次数可用接收计数器或去重后的时间戳。

## 常用查询

```promql
# WAN 下载速率，bit/s
8 * rate(node_network_receive_bytes_total{job="ax18-router",device="pppoe-wan"}[2m])

# 内存使用率，百分比
100 * (1 - router_memory_available_bytes{job="ax18-router"} / router_memory_total_bytes{job="ax18-router"})

# 距上一次成功接收的秒数，首次接收后使用
time() - ax18_last_push_timestamp_seconds{job="ax18-router"}
```

CPU 忙碌率按两分钟窗口内各模式的速率计算，从全部时间中扣除 idle 和 iowait。内存使用率使用 MemAvailable。面板颜色阈值只影响显示，没有配置通知、流量限制或防火墙动作。
