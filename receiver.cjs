'use strict';
// In-memory, single-router HTTP bridge. No dependencies or request logs.
const http = require('node:http');
const {timingSafeEqual} = require('node:crypto');
const fs = require('node:fs');
const help={
  "router_uptime_seconds": "Seconds since boot.",
  "router_memory_total_bytes": "Linux memory statistic in bytes.",
  "router_memory_available_bytes": "Linux memory statistic in bytes.",
  "router_memory_slab_unreclaimable_bytes": "Linux memory statistic in bytes.",
  "node_load1": "Linux load average.",
  "node_load5": "Linux load average.",
  "node_load15": "Linux load average.",
  "node_nf_conntrack_entries": "Current connection tracking entries.",
  "node_nf_conntrack_entries_limit": "Maximum connection tracking entries.",
  "node_cpu_seconds_total": "CPU seconds by core and mode.",
  "node_network_receive_bytes_total": "Interface cumulative statistic.",
  "node_network_receive_packets_total": "Interface cumulative statistic.",
  "node_network_receive_errs_total": "Interface cumulative statistic.",
  "node_network_receive_drop_total": "Interface cumulative statistic.",
  "node_network_transmit_bytes_total": "Interface cumulative statistic.",
  "node_network_transmit_packets_total": "Interface cumulative statistic.",
  "node_network_transmit_errs_total": "Interface cumulative statistic.",
  "node_network_transmit_drop_total": "Interface cumulative statistic.",
  "router_thermal_zone_temperature_celsius": "Temperature by sensor in degrees Celsius.",
  "router_nss_accelerated_connections": "Qualcomm ECM NSS connection gauge.",
  "router_nss_transport_accelerated_connections": "Qualcomm ECM NSS connection gauge.",
  "router_nss_pending_accelerations": "Qualcomm ECM NSS connection gauge.",
  "router_cpu_frequency_hertz": "Core frequency in Hz.",
  "router_overlay_size_bytes": "Writable filesystem size.",
  "router_overlay_avail_bytes": "Writable filesystem available.",
  "router_collector_errors": "Read errors during last sample.",
  "router_collector_duration_seconds": "Elapsed collection time."
};
const gauges = /^(?:router_(?:memory_(?:total|available|slab_unreclaimable)_bytes|uptime_seconds|overlay_(?:size|avail)_bytes|collector_(?:errors|duration_seconds))|node_(?:load(?:1|5|15)|nf_conntrack_entries(?:_limit)?))$/;
const series = [
  gauges,
  /^node_cpu_seconds_total\{cpu="[0-3]",mode="(?:user|nice|system|idle|iowait|irq|softirq|steal)"\}$/,
  /^router_cpu_frequency_hertz\{cpu="[0-3]"\}$/,
  /^node_network_(?:receive|transmit)_(?:bytes|packets|errs|drop)_total\{device="(?:eth[0-3]|br-lan|pppoe-wan|zerotier)"\}$/,
  /^router_thermal_zone_temperature_celsius\{zone="[0-6]"\}$/,
  /^router_nss_(?:accelerated_connections|pending_accelerations)\{family="ipv[46]"\}$/,
  /^router_nss_transport_accelerated_connections\{family="ipv[46]",protocol="(?:tcp|udp)"\}$/
];
function validate(body) {
  const seen = new Set(), out = [], families = new Set();
  for (const line of body.split('\n')) {
    if (!line || /^# (?:TYPE|HELP) /.test(line)) continue;
    const m = /^(\S{1,128}) (\d{1,24}(?:\.\d{1,12})?)$/.exec(line);
    if (!m || !series.some(r => r.test(m[1])) || seen.has(m[1])) return null;
    seen.add(m[1]);
    const name = m[1].split('{')[0];
    if (!families.has(name)) {
      out.push('# HELP '+name+' '+help[name]);
      out.push('# TYPE ' + name + (name.endsWith('_total') ? ' counter' : ' gauge'));
      families.add(name);
    }
    out.push(line);
  }
  return seen.has('router_uptime_seconds') && seen.has('router_collector_errors') ?
    out.join('\n')+'\n' : null;
}
function serve(host,port,handler) {
  const server = http.createServer({maxHeaderSize:2048,requestTimeout:5000,
    headersTimeout:4000,connectionsCheckingInterval:2000},handler);
  server.maxConnections=6;
  server.maxRequestsPerSocket=1;
  server.setTimeout(5000,s=>s.destroy());
  server.on('error',e=>{
    if (e.code==='EADDRNOTAVAIL') setTimeout(()=>server.listen(port,host),10000);
    else throw e;
  });
  server.listen(port,host);
}
function main(){
  const key=fs.readFileSync(__dirname+'/token','utf8').trim();
  if (!/^[a-f0-9]{64}$/.test(key)) throw Error('Bad key format');
  const auth=Buffer.from('Bearer '+key);
  let last=0, interval=0, count=0, snapshot='';
  serve('10.147.20.205',19897,(req,res)=>{
    function reply(code){res.writeHead(code,{'Connection':'close'});res.end();}
    const value=Buffer.from(req.headers.authorization||'');
    if (req.socket.remoteAddress!=='10.147.20.97' || value.length!==auth.length ||
        !timingSafeEqual(value,auth)) return reply(403);
    if (req.method!=='POST'||req.url!=='/push') return reply(404);
    const length=Number(req.headers['content-length']);
    if (!Number.isInteger(length)||length<1||length>24576) return reply(413);
    let body='';
    req.on('error',()=>{});
    req.setEncoding('latin1');
    req.on('data',s=>{body+=s;});
    req.on('end',()=>{
      const data=validate(body);
      if (!data || body.length!==length) return reply(400);
      const now=Date.now()/1000;
      interval=last ? now-last : 0;
      last=now; count++; snapshot=data;
      reply(204);
    });
  });
  serve('127.0.0.1',19898,(req,res)=>{
    if(req.method!=='GET'||req.url!=='/metrics'){res.writeHead(404);return res.end();}
    const age=Date.now()/1000-last;
    const fresh=last>0 && age>=0 && age<=75;
    res.writeHead(200,{'Content-Type':'text/plain; version=0.0.4; charset=utf-8','Cache-Control':'no-store'});
    res.end('# HELP ax18_pushes_total Accepted snapshots since receiver startup.\n# TYPE ax18_pushes_total counter\nax18_pushes_total '+count+
      '\n# HELP ax18_last_push_timestamp_seconds Unix time of last accepted snapshot.\n# TYPE ax18_last_push_timestamp_seconds gauge\nax18_last_push_timestamp_seconds '+last+
      '\n# HELP ax18_push_interval_seconds Seconds between the two latest accepted snapshots.\n# TYPE ax18_push_interval_seconds gauge\nax18_push_interval_seconds '+interval.toFixed(3)+
      '\n# HELP ax18_snapshot_fresh One if latest snapshot is at most 75 seconds old.\n# TYPE ax18_snapshot_fresh gauge\nax18_snapshot_fresh '+Number(fresh)+'\n'+(fresh?snapshot:''));
  });
}
if(require.main===module)main();
module.exports={validate};
