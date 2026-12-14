'use strict';
// Exercise handlers without sockets, credentials or changing the Mac clock.
const assert=require('node:assert/strict');
const fs=require('node:fs'),vm=require('node:vm'),events=require('node:events');
const {validate}=require('./receiver.cjs');
const sample='router_uptime_seconds 123.01\nrouter_collector_errors 0\nnode_load1 0.15\n';
for(const bad of [sample+sample,sample+'up 0\n',sample+'node_load5{job="foo"} 1\n',sample+'node_load5 NaN\n','']) assert.equal(validate(bad),null);
const network = 'router_net_lan_configured 0\n' +
  'router_net_state{check="ipv6"} 1\n' +
  'router_net_ping_rtt_max_seconds{target="alidns6"} 0.015\n' +
  'router_net_https_phase_seconds{target="alidns6",phase="tls"} 0.051\n' +
  'router_net_dns_status{resolver="ipv4",type="aaaa"} 0\n' +
  'router_net_outage_start_timestamp_seconds{check="ipv6",slot="3"} 1797161000\n';
assert.match(validate(sample + network), /router_net_state\{check="ipv6"\} 1/);
for (const bad of [
  network.replace('slot="3"', 'slot="4"'),
  network.replace('target="alidns6"', 'target="192.168.1.3"'),
  network.replace('phase="tls"', 'phase="login"'),
  network.replace('check="ipv6"', 'check="other"')
]) assert.equal(validate(sample + bad), null);
let now=123456000,ports={},recorded;
const mod={exports:{}};
function mock(id){
  if(id==='node:fs')return {readFileSync:()=> 'a'.repeat(64)};
  if(id==='./second-store.cjs')return {...require(id),openSeconds:()=>({write(rows){recorded=rows}})};
  if(id==='node:http')return {createServer:(cfg,handler)=>({on(){},setTimeout(){},listen(port,host){ports[port]={handler,host}}})};
  return require(id);
}
mock.main=mod;
vm.runInNewContext(fs.readFileSync('receiver.cjs','utf8'),{module:mod,require:mock,__dirname:'.',Buffer,Date:{now:()=>now}});
assert.equal(ports[19897].host,'10.147.20.205');
assert.equal(ports[19898].host,'127.0.0.1');
function call(body,from='10.147.20.97',auth='a'.repeat(64)){
  const req=new events.EventEmitter(),result={};
  Object.assign(req,{url:body?'/push':'/metrics',method:body?'POST':'GET',socket:{remoteAddress:from},
    headers:{authorization:'Bearer '+auth,'content-length':body?.length},setEncoding(){}});
  ports[body?19897:19898].handler(req,{writeHead(c){result.code=c},end(b){result.body=b}});
  if(body){req.emit('data',body);req.emit('end')}
  return result;
}
assert.match(call().body,/ax18_snapshot_fresh 0/);
assert.equal(call(sample,'10.147.20.98').code,403);
assert.equal(call(sample,undefined,'b'.repeat(64)).code,403);
assert.equal(call(sample.repeat(1000)).code,413);
assert.equal(call(sample+sample).code,400);
assert.equal(call(sample).code,204);
now+=30000;
const seconds = '# AX18_SECOND 123484 1800 -1 1000 200 300 1 2 0 0\n' +
  '# AX18_SECOND 123485 -2 3200 0 0 0 0 0 0 0\n';
assert.equal(call(sample+network+seconds).code,204);
assert.deepEqual(recorded.map(row=>row.slice(0,4)), [[123484,1800,-1,1000],[123485,-2,3200,0]]);
assert.equal(call(sample+seconds.replace('1800', '-3')).code,400);
assert.doesNotMatch(call().body,/AX18_SECOND/);
assert.match(call().body,/router_net_lan_configured 0/);
assert.match(call().body,/ax18_push_interval_seconds 30.000/);
now+=75000;
assert.match(call().body,/node_load1 0.15/);
now+=1;
assert.match(call().body,/ax18_snapshot_fresh 0/);
assert.doesNotMatch(call().body,/node_load1|router_net_/);
assert.equal(call(sample).code,204);
assert.match(call().body,/ax18_snapshot_fresh 1/);
const {openSeconds,splitRouter}=require('./second-store.cjs');
const {DatabaseSync}=require('node:sqlite');
const os=require('node:os'),path=require('node:path');
const tmp=fs.mkdtempSync(path.join(os.tmpdir(),'ax18-seconds-'));
try {
  const dbPath=path.join(tmp,'seconds.sqlite');
  const writer=openSeconds(dbPath);
  const batch=splitRouter(seconds,123485).rows;
  writer.write(batch,123485);
  writer.write(batch,123485);
  writer.close();
  const db=new DatabaseSync(dbPath,{readOnly:true});
  assert.deepEqual(db.prepare('SELECT ts FROM router_second ORDER BY ts').all().map(r=>r.ts),[123484,123485]);
  db.close();
} finally {
  fs.rmSync(tmp,{recursive:true,force:true});
}
console.log('PASS: address, auth, payload, cadence, expiry, recovery');
