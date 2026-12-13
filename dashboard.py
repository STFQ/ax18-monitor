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
        options=dict(legend=dict(showLegend=True,displayMode='list',placement='bottom',calcs=[]),tooltip=dict(mode='multi',sort='desc'))
        base['custom']=dict(drawStyle='line',lineInterpolation='linear',lineWidth=2,fillOpacity=10,gradientMode='opacity',pointSize=4,showPoints='auto',spanNulls=False,axisPlacement='auto',stacking=dict(mode='none',group='A'),thresholdsStyle=dict(mode='off'))
    P.append(dict(type=kind,id=len(P)+1,title=title,description=desc,datasource=D,targets=targets,gridPos=dict(x=x,y=y,w=w,h=h),options=options,fieldConfig=dict(defaults=base,overrides=[])))
def stat(i,title,q,unit,**kw):
    panel(title,4*i,0,4,4,[(title,q)],unit,True,**kw)
def graph(i,y,title,queries,unit,**kw):
    panel(title,i*12,y,12,8,queries,unit,**kw)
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
row(12,'系统资源')
graph(0,13,'CPU 忙碌率  ·  分核心',[('核心 {{cpu}}','100 * (1 - sum by(cpu) ('+rate('node_cpu_seconds_total','mode=~"idle|iowait"')+') / sum by(cpu) ('+rate('node_cpu_seconds_total')+'))')],'percent',maximum=100)
graph(1,13,'内存分配',[('可用',m('router_memory_available_bytes')),('已用',m('router_memory_total_bytes')+' - '+m('router_memory_available_bytes')),('不可回收 Slab',m('router_memory_slab_unreclaimable_bytes'))],'bytes',desc='不可回收 Slab 包含在已用内存中。')
graph(0,21,'系统负载',[(str(n)+' 分钟',m('node_load'+str(n))) for n in [1,5,15]],'short',dec=2)
graph(1,21,'芯片温度',[('区域 {{zone}}',m('router_thermal_zone_temperature_celsius'))],'celsius')
graph(0,29,'CPU 频率',[('核心 {{cpu}}',m('router_cpu_frequency_hertz'))],'hertz',dec=2)
graph(1,29,'可写闪存  ·  overlay',[('可用',m('router_overlay_avail_bytes')),('已用',m('router_overlay_size_bytes')+' - '+m('router_overlay_avail_bytes'))],'bytes')
row(37,'转发与硬件加速')
graph(0,38,'连接跟踪表  ·  当前条目',[('已跟踪',m('node_nf_conntrack_entries'))],'short',dec=0)
graph(1,38,'NSS 硬件加速连接',[('{{family}}',m('router_nss_accelerated_connections')),('{{family}} 待加速',m('router_nss_pending_accelerations'))],'short',dec=0)
graph(0,46,'NSS 加速连接  ·  协议分布',[('{{family}} · {{protocol}}',m('router_nss_transport_accelerated_connections'))],'short',dec=0)
graph(1,46,'LAN 网桥吞吐量',traffic('br-lan'),'bps',desc='Linux 网桥计数，硬件转发的流量可能不经过该接口。')
graph(0,54,'接口丢包速率',[('{{device}}',rate('node_network_receive_drop_total')+' + '+rate('node_network_transmit_drop_total'))],'pps',dec=3,desc='每个接口分别统计接收和发送的丢包，不跨接口相加。')
graph(1,54,'接口错误速率',[('{{device}}',rate('node_network_receive_errs_total')+' + '+rate('node_network_transmit_errs_total'))],'pps',dec=3)
row(62,'采集链路')
graph(0,63,'Mac 收到快照的间隔',[('间隔',m('ax18_push_interval_seconds')+' > 0')],'s',dec=2)
graph(1,63,'路由器单次采集耗时',[('采集','1000 * '+m('router_collector_duration_seconds'))],'ms',dec=2,desc='只包含读取与格式化，不含网络传输。')
graph(0,71,'单次采集读取错误',[('读取错误',m('router_collector_errors'))],'short',dec=0)
graph(1,71,'WAN 包速率',[(label,net(d,'pppoe-wan','packets')) for label,d in [('下载','receive'),('上传','transmit')]],'pps')
dashboard=dict(uid='ax18-router-performance',title='AX18 · 路由器性能',tags=['AX18','ZeroTier','QWRT'],schemaVersion=39,version=1,timezone='browser',time={'from':'now-15m','to':'now'},refresh='30s',editable=False,graphTooltip=1,panels=P,description='每 30 秒经 ZeroTier 上报。吞吐量和 CPU 采用两分钟滑动窗口，网络接口不可叠加。')
with open('ax18-router.json','w') as f:json.dump(dashboard,f,ensure_ascii=False,indent=2)
