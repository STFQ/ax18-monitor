# AX18 秒级网络监控

Grafana 看板的「AX18 秒级网络」按采样时间显示 AX18 到两个公网目标的延迟和未应答次数，以及 WAN 吞吐量、接口丢弃和错误。所有样本由 AX18 采集。选择一小时以内的时间范围可逐秒查看。更长时间范围显示分组的峰值或事件总数。

- AX18 每秒通过 `pppoe-wan` 向 `223.5.5.5` 和 `119.29.29.29` 各发送一个 ICMP 请求，并读一次 PPPoE 接口计数器。接口丢弃和错误来自 Linux 接口计数，公网丢包看各探测点的未应答记录。路由器每 30 秒通过 ZeroTier 上传。
- 接收端将秒级数据写入 `seconds.sqlite`，写入成功后确认。发送端在内存保留最多 900 条记录，补传时每批最多 120 条。Mac 保留约 15 天数据。同一来源和时间戳的重传只写一次。
- RTT 单位为微秒，`-1` 表示未收到响应，`-2` 表示采集器出现本地错误。首次读计数器、WAN 接口变化、计数复位或采样间隔异常时，吞吐量、丢弃和错误留空。AX18 和接收端需使用同步的系统时钟。

## 部署组件

先安装 `receiver.cjs` 和 `second-store.cjs` 到原 Mac 接收目录并重启服务，再更新路由器二进制。将 `seconds-datasource.yaml` 放入现有 Grafana 的 `provisioning/datasources`，将重建的 `ax18-router.json` 放入现有 `dashboards`。Grafana 使用只读连接访问 SQLite。变更数据源后重启 Grafana，并用 `make check-live` 验证数据和看板。
