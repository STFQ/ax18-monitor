# AX18 路由器性能监控

**路由器端采集器使用 C 编写。** [采集器入口](agent.c) · [网络探测](network_probe.c) · [秒级 WAN 采样](second_sample.c)

采集器在 QWRT AX18 上运行，每 30 秒通过 ZeroTier 将性能数据发送到 Mac。常规指标保留最近一次有效快照，公网探测和 WAN 接口的秒级数据写入本机 SQLite。[AX18 秒级网络监控](docs/seconds.md)

[打开本机 Grafana 看板](http://127.0.0.1:3308/d/ax18-router-performance/ax18-c2b7-e8b7af-e794b1-e599a8-e680a7-e883bd) · [开发指南](docs/development.md) · [指标与协议](docs/metrics.md) · [运维与回退](docs/operations.md) · [网络健康与内网目标配置](docs/network-health.md)

```text
AX18 10.147.20.97    →  Mac 10.147.20.205:19897/push
                              ↓  内存快照
Grafana :3308        ←  Prometheus :9090  →  127.0.0.1:19898/metrics
```

## 从这里开始

主分支为 `main`。修改工作区、提交或推送代码不会自动部署。仓库包含本机路径、内网地址和性能样本，向外分享前请脱敏。

```sh
git status
make check        # 离线检查，无需路由器在线
make build-agent  # 输出 build/ax18-metrics
make check-live   # 只读验证本机 Grafana、Prometheus 与上报间隔
```

| 工作项 | 入口 |
| --- | --- |
| 路由器采集和推送 | [agent.c](agent.c) · [procd 脚本](ax18-metrics.init) |
| 网络连通性 | [探测器](network_probe.c) · [路由器配置示例](ax18-metrics.conf.example) |
| 秒级公网与 WAN 指标 | [路由器采集](second_sample.c) · [Mac 存储](second-store.cjs) |
| Mac 接收和鉴权 | [receiver.cjs](receiver.cjs) · [LaunchAgent](local.ax18.metrics.plist) |
| 监控配置 | [Prometheus 任务片段](job.yml) · [面板生成器](dashboard.py) · [Grafana JSON](ax18-router.json) |
| 验证 | [接收端测试](test-receiver.cjs) · [查询验证](verify.py) · [接收统计](sample_stats.py) |
| 部署基线 | [初次验证记录](verification.txt) · [路由器样本](docs/example.prom) |

### 首次部署基线

2026-12-13 在本机验证。静态程序 63,456 字节，单线程，nice 10，路由器常驻内存观测值 112 KiB。初次验证中记录了 7 次推送，平均间隔 30.02 秒。该记录用于后续对照，当前状态以看板为准。

本地目录与发布压缩包保留首版二进制 `ax18-metrics`。Git 忽略二进制、缓存、令牌和完整宿主机配置。新的 Git 副本可用 Makefile 重建程序。
