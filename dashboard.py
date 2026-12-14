import json
D={'type':'prometheus','uid':'live-studio-prometheus'}
P=[]
def m(name,labels=''):
    return name+'{job="ax18-router"'+(','+labels if labels else '')+'}'
def rate(name,labels=''):
    return 'rate('+m(name,labels)+'[2m])'
def net(direction,dev,kind="bytes"):
    return rate('node_network_'+direction+'_'+kind+'_total','device="'+dev+'"')
def panel(title,x,y,w,h,queries,unit='short',instant=False,limits=None,dec=1,desc='',maximum=None,mapping=None):
    kind='stat' if instant else 'timeseries'
    targets=[dict(refId=chr(65+i),expr=q,legendFormat=l,datasource=D,range=not instant,instant=instant,editorMode='code') for i,(l,q) in enumerate(queries)]
    steps=[dict(color='green',value=None)]
    if limits: steps+=[dict(color='orange',value=limits[0]),dict(color='red',value=limits[1])]
    base=dict(unit=unit,decimals=dec,min=0,noValue='—',color=dict(mode='palette-classic'),thresholds=dict(mode='absolute',steps=steps))
    if maximum: base['max']=maximum
    if instant:
        options=dict(reduceOptions=dict(values=False,calcs=['lastNotNull'],fields=''),orientation='horizontal',textMode='value',colorMode='value',graphMode='none',justifyMode='center',wideLayout=True)
        base['color']=dict(mode='thresholds') if limits or mapping else dict(mode='fixed',fixedColor='#63B9F5')
        if mapping:base['mappings']=[dict(type='value',options=mapping)]
    else:
        legend=dict(showLegend=True,displayMode='table',placement='bottom',calcs=['lastNotNull','mean','max','min'])
        options=dict(legend=legend,tooltip=dict(mode='multi',sort='desc'))
        base['custom']=dict(drawStyle='line',lineInterpolation='linear',lineWidth=2,fillOpacity=10,gradientMode='opacity',pointSize=4,showPoints='auto',spanNulls=False,axisPlacement='auto',stacking=dict(mode='none',group='A'),thresholdsStyle=dict(mode='off'))
    P.append(dict(type=kind,id=len(P)+1,title=title,description=desc,datasource=D,targets=targets,gridPos=dict(x=x,y=y,w=w,h=h),options=options,fieldConfig=dict(defaults=base,overrides=[])))
def stat(i,title,q,unit,**kw):
    panel(title,4*i,0,4,4,[(title,q)],unit,True,**kw)
def graph(i,y,title,queries,unit,**kw):
    panel(title,i*12,y,12,10,queries,unit,**kw)
def row(y,title):
    P.append(dict(type='row',id=len(P)+1,title=title,collapsed=False,panels=[],gridPos=dict(x=0,y=y,w=24,h=1)))
health='max('+m('up')+' * '+m('ax18_snapshot_fresh')+' * ((time() - '+m('ax18_last_push_timestamp_seconds')+') <= bool 75)) or vector(0)'
cpu='100 * (1 - sum('+rate('node_cpu_seconds_total','mode=~"idle|iowait"')+') / sum('+rate('node_cpu_seconds_total')+'))'
mem='100 * (1 - '+m('router_memory_available_bytes')+' / '+m('router_memory_total_bytes')+')'
ct='100 * '+m('node_nf_conntrack_entries')+' / '+m('node_nf_conntrack_entries_limit')
temp='max('+m('router_thermal_zone_temperature_celsius')+')'
stat(0,'ZeroTier 上报',health,'none',dec=0,mapping={'0':dict(text='中断',color='red'),'1':dict(text='正常',color='green')},desc='接收端抓取失败或超过 75 秒未收到有效快照时标记中断。')
stat(1,'CPU 忙碌率',cpu+' and on() ('+health+' == 1)','percent',limits=(75,90),desc='最近两分钟内，四核合计非空闲且非 I/O 等待的时间占比。')
stat(2,'内存使用率',mem,'percent',limits=(75,90))
stat(3,'最高温度',temp,'celsius',desc='七个片上传感器中的最高读数。')
stat(4,'连接跟踪表占用',ct,'percent',limits=(70,90),dec=2)
stat(5,'连续运行',m('router_uptime_seconds'),'dtdurations',dec=0)
def traffic(dev):
    return [('接收','8 * '+net('receive',dev)),('发送','8 * '+net('transmit',dev))]
graph(0,4,'WAN 吞吐量  ·  PPPoE',traffic('pppoe-wan'),'bps',desc='接收为下载，发送为上传。按逻辑接口计数器计算两分钟平均速率。')
graph(1,4,'ZeroTier 吞吐量',traffic('zerotier'),'bps',desc='包括经由 ZeroTier 的管理和指标流量。')
row(14,'系统资源')
graph(0,15,'CPU 忙碌率  ·  分核心',[('核心 {{cpu}}','100 * (1 - sum by(cpu) ('+rate('node_cpu_seconds_total','mode=~"idle|iowait"')+') / sum by(cpu) ('+rate('node_cpu_seconds_total')+'))')],'percent',maximum=100)
graph(1,15,'内存分配',[('可用',m('router_memory_available_bytes')),('已用',m('router_memory_total_bytes')+' - '+m('router_memory_available_bytes')),('不可回收 Slab',m('router_memory_slab_unreclaimable_bytes'))],'bytes',desc='不可回收 Slab 包含在已用内存中。')
graph(0,25,'系统负载',[(str(n)+' 分钟',m('node_load'+str(n))) for n in [1,5,15]],'short',dec=2)
graph(1,25,'芯片温度',[('区域 {{zone}}',m('router_thermal_zone_temperature_celsius'))],'celsius')
graph(0,35,'CPU 频率',[('核心 {{cpu}}',m('router_cpu_frequency_hertz'))],'hertz',dec=2)
graph(1,35,'可写闪存  ·  overlay',[('可用',m('router_overlay_avail_bytes')),('已用',m('router_overlay_size_bytes')+' - '+m('router_overlay_avail_bytes'))],'bytes')
row(45,'转发与硬件加速')
graph(0,46,'连接跟踪表  ·  当前条目',[('已跟踪',m('node_nf_conntrack_entries'))],'short',dec=0)
graph(1,46,'NSS 硬件加速连接',[('{{family}}',m('router_nss_accelerated_connections')),('{{family}} 待加速',m('router_nss_pending_accelerations'))],'short',dec=0)
graph(0,56,'NSS 加速连接  ·  协议分布',[('{{family}} · {{protocol}}',m('router_nss_transport_accelerated_connections'))],'short',dec=0)
graph(1,56,'LAN 网桥吞吐量',traffic('br-lan'),'bps',desc='Linux 网桥计数，硬件转发的流量可能不经过该接口。')
graph(0,66,'接口丢包速率',[('{{device}}',rate('node_network_receive_drop_total')+' + '+rate('node_network_transmit_drop_total'))],'pps',dec=3,desc='每个接口分别统计接收和发送的丢包，不跨接口相加。')
graph(1,66,'接口错误速率',[('{{device}}',rate('node_network_receive_errs_total')+' + '+rate('node_network_transmit_errs_total'))],'pps',dec=3)
row(76,'采集链路')
graph(0,77,'Mac 收到快照的间隔',[('间隔',m('ax18_push_interval_seconds')+' > 0')],'s',dec=2)
graph(1,77,'路由器单次采集耗时',[('采集','1000 * '+m('router_collector_duration_seconds'))],'ms',dec=2,desc='只包含读取与格式化，不含网络传输。')
graph(0,87,'单次采集读取错误',[('读取错误',m('router_collector_errors'))],'short',dec=0)
graph(1,87,'WAN 包速率',[(label,net(d,'pppoe-wan','packets')) for label,d in [('下载','receive'),('上传','transmit')]],'pps')

# Keep the original panel IDs when inserting the network section near the top.
original_panels = len(P)
state_base = {'0': dict(text='中断', color='red'), '1': dict(text='正常', color='green'),
              '2': dict(text='连续确认中', color='orange'), '3': dict(text='未知', color='gray'),
              '4': dict(text='待配置', color='gray')}
link_state = {'0': dict(text='不可达', color='red'), '1': dict(text='正常', color='green')}
peer_state = {'0': dict(text='无路径', color='red'), '1': dict(text='直连', color='green'),
              '2': dict(text='中继', color='orange')}
https_state = {str(i): dict(text=label, color=color) for i, (label, color) in enumerate([
    ('成功', 'green'), ('DNS 失败', 'orange'), ('TCP 失败', 'red'),
    ('TLS 失败', 'red'), ('HTTP 异常', 'red'), ('探测错误', 'gray')])}
dns_state = {str(i): dict(text=label, color=color) for i, (label, color) in enumerate([
    ('成功', 'green'), ('超时或不可达', 'red'), ('响应错误', 'red'),
    ('缺少记录', 'orange'), ('探测错误', 'gray')])}

def probe(metric, labels=''):
    return m('router_net_' + metric, labels)

def probe_state(check):
    query = probe('state', f'check="{check}"')
    if check == 'lan':
        query += ' or on() (4 + 0 * (' + probe('lan_configured') + ' == 0))'
    return query

def timeline(title, x, y, w, h, queries, mapping, desc=''):
    panel(title,x,y,w,h,queries,'none',dec=0,desc=desc)
    item = P[-1]
    item['type'] = 'state-timeline'
    item['options'] = dict(mergeValues=True,showValue='auto',rowHeight=0.8,
                           tooltip=dict(mode='single'),legend=dict(showLegend=False))
    defaults = item['fieldConfig']['defaults']
    defaults.pop('custom')
    defaults.update(color=dict(mode='thresholds'),mappings=[dict(type='value', options=mapping)])

checks = [('内网', 'lan'), ('PPPoE', 'pppoe'), ('公网 IPv4', 'ipv4'),
          ('公网 IPv6', 'ipv6'), ('IPv4 DNS', 'dns4'), ('IPv6 DNS', 'dns6')]
ping_name = {'lan': '内网', 'modem': '光猫', 'alidns4': '阿里 IPv4', 'dnspod4': '腾讯 IPv4',
             'alidns6': '阿里 IPv6', 'baidu6': '百度 IPv6'}
https_name = {'alidns4': '阿里固定 IPv4', 'baidu4': '百度固定 IPv4', 'alidns6': '阿里固定 IPv6',
              'baidu6': '百度固定 IPv6', 'domain4': '域名访问 IPv4', 'domain6': '域名访问 IPv6'}

row(14,'网络健康')
for i, (title, check) in enumerate(checks):
    panel(title,4*i,15,4,4,[(title,probe_state(check))],'none',True,dec=0,mapping=state_base,
          desc='每个公网地址族使用两家固定 IP HTTPS 服务判断连通性。' if check in ('ipv4','ipv6') else '')
graph(0,19,'内网目标延迟',[
    (title, '1000 * '+probe(metric,'target="lan"')) for title, metric in
    [('中位数','ping_rtt_median_seconds'), ('最高','ping_rtt_max_seconds'),
     ('最大相邻变化','ping_rtt_change_seconds')]], 'ms', dec=2,
    desc='AX18 每 3 秒采样。每个点摘要最近 60 秒。请先在 AX18 配置内网目标。')
graph(1,19,'光猫和公网 RTT 峰值',[
    (title,'1000 * '+probe('ping_rtt_max_seconds',f'target="{target}"'))
    for target,title in ping_name.items() if target != 'lan'], 'ms', dec=2)
graph(0,29,'探测丢包率',[
    (title,'100 * '+probe('ping_loss_ratio',f'target="{target}"'))
    for target,title in ping_name.items()], 'percent', maximum=100,
    desc='分目标显示最近 60 秒，只有已执行的探测进入分母。')
graph(1,29,'有效探测样本数',[
    (title,probe('ping_samples',f'target="{target}"')) for target,title in ping_name.items()], 'short', dec=0)
graph(0,39,'DNS 查询耗时',[('DNS {{resolver}} · {{type}}','1000 * '+probe('dns_duration_seconds'))],
      'ms', dec=1, desc='IPv4 和 IPv6 解析器各查 A、AAAA。超时会显示在状态图。')
graph(1,39,'普通域名访问分阶段耗时',[
    (family+' · {{phase}}','1000 * '+probe('https_phase_seconds',f'target="domain{version}"'))
    for version,family in [(4,'IPv4'),(6,'IPv6')]], 'ms', dec=1)
timeline('中断和恢复',0,49,24,10,
         [(title,probe_state(check)) for title,check in checks] + [('内网 TCP',probe_state('lan_tcp'))],
         state_base,'内网连续三轮失败约 6–9 秒确认为中断。公网与 DNS 连续三轮失败约 20–30 秒确认。PPPoE 按会话状态。')
timeline('HTTPS 各目标结果',0,59,12,10,[(title,probe('https_stage',f'target="{target}"'))
         for target,title in https_name.items()],https_state)
timeline('DNS 各查询结果',12,59,12,10,[('DNS {{resolver}} · {{type}}',probe('dns_status'))],dns_state)
timeline('接入和路由状态',0,69,12,10,[(title,probe('link_up',f'link="{label}"')) for title,label in
         [('WAN 物理链路','wan_carrier'),('光猫管理地址','modem'),('IPv4 默认路由','ipv4_default'),
          ('IPv6 默认路由','ipv6_default'),('IPv6 委派前缀','ipv6_prefix')]],link_state)
timeline('ZeroTier 对端路径',12,69,12,10,[('Mac 对端',probe('zerotier_peer_mode'))],peer_state,
         '由 AX18 读取对端直连或中继状态。Mac 上报新鲜度仍在页首。')

# Grafana merges instant tables by the common labels and hides the scrape metadata.
panel('最近的网络中断',0,79,16,8,[(label,query) for label,query in [
    ('开始','1000 * '+probe('outage_start_timestamp_seconds')),
    ('恢复','1000 * ('+probe('outage_end_timestamp_seconds')+' > 0)'),
    ('时长',probe('outage_duration_seconds'))]],'none',True,
    desc='每项保留最近四次。slot 0 是最近一次。恢复为空表示尚未观测到恢复。')
events = P[-1]
events['type'] = 'table'
events['options'] = dict(showHeader=True,sortBy=[dict(displayName='开始',desc=True)])
events['fieldConfig']['defaults'] = dict(noValue='—')
for target in events['targets']:
    target['format'] = 'table'
    target.pop('legendFormat')
events['transformations'] = [dict(id='merge',options={}),dict(id='organize',options=dict(
    excludeByName={'Time':True,'job':True,'instance':True},
    renameByName={'check':'检测项','slot':'最近序号','Value #A':'开始','Value #B':'恢复','Value #C':'时长'}))]
events['fieldConfig']['overrides'] = [
    dict(matcher=dict(id='byName',options=name),properties=[dict(id='unit',value=unit)])
    for name,unit in [('开始','dateTimeAsIso'),('恢复','dateTimeAsIso'),('时长','s')]]
panel('PPPoE 重连次数',16,79,8,4,[('当前进程',probe('pppoe_reconnects_total'))],'short',True,dec=0)
panel('ZeroTier 对端延迟',16,83,8,4,[('估算 RTT','1000 * '+probe('zerotier_peer_latency_seconds'))],
      'ms',True,dec=1)
for item in P[:original_panels]:
    if item['gridPos']['y'] >= 14:
        item['gridPos']['y'] += 73

seconds_source = dict(type='frser-sqlite-datasource', uid='ax18-seconds-sqlite')

def second_query(fields):
    columns = ', '.join(f'{expr} AS "{name}"' for name, expr in fields)
    names = ', '.join(f'"{name}"' for name, _ in fields)
    return f'''WITH RECURSIVE bounds(lo, hi, step) AS (
      SELECT CAST(($__from + 999) / 1000 AS INTEGER), CAST($__to / 1000 AS INTEGER),
             MAX(1, CAST(($__to - $__from + 3599999) / 3600000 AS INTEGER))
    ), grid(bucket) AS (
      SELECT lo / step FROM bounds WHERE lo <= hi
      UNION ALL SELECT bucket + 1 FROM grid, bounds WHERE bucket < hi / step
    ), samples AS (
      SELECT ts / step AS bucket, {columns} FROM bounds CROSS JOIN router_second
      WHERE ts BETWEEN lo AND hi GROUP BY ts / step
    ) SELECT grid.bucket * step AS time, {names} FROM grid CROSS JOIN bounds
      LEFT JOIN samples ON samples.bucket = grid.bucket ORDER BY time'''

def second_graph(i, y, title, fields, unit, desc, dec=1):
    graph(i, y, title, [], unit, desc=desc, dec=dec)
    item = P[-1]
    item['datasource'] = seconds_source
    query = second_query(fields)
    item['targets'] = [dict(refId='A', datasource=seconds_source, queryText=query,
                            rawQueryText=query, queryType='table', timeColumns=['time'])]

def probe_expr(column, count=False):
    if count:
        return f'SUM(CASE WHEN {column} = -1 THEN 1 WHEN {column} >= 0 THEN 0 END)'
    return f'MAX(CASE WHEN {column} >= 0 THEN {column} / 1000.0 END)'

paths = [('阿里 223.5.5.5', 'ali_us'), ('腾讯 119.29.29.29', 'tencent_us')]
def probes(count=False):
    return [(name, probe_expr(col, count)) for name, col in paths]

for item in P:
    if item['gridPos']['y'] >= 14:
        item['gridPos']['y'] += 21
row(14, 'AX18 秒级网络')
second_graph(0, 15, 'AX18 到公网延迟', probes(), 'ms',
             'AX18 每秒向两个公网目标各发一个 ICMP 请求。缩放到一小时以内可逐秒查看，较长时间范围显示每个分组的峰值。')
second_graph(1, 15, '公网探测未应答', probes(True), 'short',
             '每秒 1 表示未应答，0 表示已应答，空白表示没有有效观测。超过一小时按分组统计未应答次数。', dec=0)
second_graph(0, 25, 'WAN 每秒吞吐量', [
    ('下载', 'MAX(8000.0 * rx_bytes / NULLIF(period_ms, 0))'),
    ('上传', 'MAX(8000.0 * tx_bytes / NULLIF(period_ms, 0))')], 'bps',
    'pppoe-wan 字节变化量除以实际采样间隔。较长时间范围显示每个分组的峰值。')
second_graph(1, 25, 'WAN 接口丢弃和错误', [
    (name, f'SUM(CASE WHEN period_ms > 0 THEN {col} END)') for name, col in
    [('接收丢弃', 'rx_drop'), ('发送丢弃', 'tx_drop'), ('接收错误', 'rx_err'), ('发送错误', 'tx_err')]],
    'short', '来自 pppoe-wan 接口计数器。计数器复位、接口消失或采样间隔异常时留空。', dec=0)
P.sort(key=lambda item: (item['gridPos']['y'], item['gridPos']['x']))

dashboard=dict(uid='ax18-router-performance',title='AX18 · 路由器性能',tags=['AX18','ZeroTier','QWRT'],schemaVersion=39,version=1,timezone='browser',time={'from':'now-15m','to':'now'},refresh='30s',editable=False,graphTooltip=1,panels=P,description='AX18 每 30 秒经 ZeroTier 上报。秒级网络图保留采样时间，常规吞吐量和 CPU 图采用两分钟窗口。')
with open('ax18-router.json','w') as f:json.dump(dashboard,f,ensure_ascii=False,indent=2)
