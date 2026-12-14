# AX18 网络健康

AX18 采样，Mac 接收快照，Prometheus 保存历史，Grafana 展示。原有 30 秒上报间隔继续使用。

| 间隔 | 观测项 | 用法 |
| --- | --- | --- |
| 3 秒 | WAN 物理链路、光猫、内网目标和公网 ICMP | 看最近 60 秒内的样本数、丢包率、RTT 中位数、最高值和相邻成功样本最大变化。内网可单独启用 TCP 探测 |
| 10 秒 | PPPoE、IPv4／IPv6 路由和委派前缀 | 识别物理链路、拨号和地址族异常，同时记录观测到的重拨 |
| 10 秒 | 两家固定 IP HTTPS 服务，各强制 IPv4／IPv6 | 用 AliDNS 和百度独立判断每个地址族的出口。固定 IP 仍使用对应域名校验证书，期望 HTTP 200。单一目标异常可在 HTTPS 状态图中看见 |
| 10 秒 | 普通域名 HTTPS、LAN 客户端使用的 IPv4 和 IPv6 DNS | 普通域名 HTTPS 使用路由器系统解析器。独立 DNS 检测按 DHCP 配置选择 IPv4 解析器，按 DHCPv6／RA 配置或 LAN 地址选择 IPv6 解析器，各查 A 和 AAAA |
| 10 秒 | ZeroTier 对端、推送最近成功时间 | 配置 Mac 的对端 ID 后显示直连、中继和延迟。接收端仍独立展示上报新鲜度 |

## 配置内网目标

AX18 上的配置文件为 `/etc/ax18-metrics.conf`。默认留空 LAN 目标，Grafana 显示待配置。选择一台常开的固定地址设备，填入实际 IPv4 或 IPv6。如果这台设备还提供稳定的 TCP 服务，可配置端口。示例在 [ax18-metrics.conf.example](../ax18-metrics.conf.example)。已经部署的配置可能含有 ZeroTier 对端 ID，编辑时保留该行。

```sh
vi /etc/ax18-metrics.conf
/usr/sbin/ax18-metrics --once /etc/ax18-metrics.conf
/etc/init.d/ax18-metrics restart
```

添加 `lan_target=<实际地址>` 后，检查输出中的 `router_net_lan_configured` 为 1、`router_net_config_errors` 为 0。未设置 `lan_tcp_port` 时使用 ICMP；设置端口时，TCP 通断独立展示。重启后等待一到两个上报周期，看板会出现内网曲线。路由器视角覆盖其到目标的路径。若目标接在特定 AP 后，测到的结果也包含该段 Wi-Fi。

## 阅读故障记录

- 内网连续 3 轮失败才确认中断。单次延迟尖峰和零星丢包可从 60 秒窗口观察。
- 公网某个地址族连续 3 轮中，每轮两家 HTTPS 目标都失败才确认该地址族中断。DNS 同样连续 3 轮确认。缺少探测工具或执行异常显示为未知。
- 事件起点是第一轮观测到失败的时间，恢复是第一轮观测到成功的时间。持续时间按单调时钟计算。每项在 AX18 内存保留最近 4 次，重新上报时一并发送。采集器重启会清空尚未上报的记录。
- 看板上的断线状态受 30 秒上报节奏影响。通过事件表查看路由器记录的起止时间。推送链路断开期间，Prometheus 的数据会在现有的新鲜度窗口后出现空档。

固定百度 IP 若因服务调整失效，支持在 AX18 配置文件通过 `baidu4` 和 `baidu6` 更新。DNS 也可使用 `dns4`、`dns6` 显式覆盖。保持 HTTPS 固定地址探测失败与普通域名探测失败分别展示。
