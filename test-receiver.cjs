'use strict';
// Exercise handlers without sockets, credentials or changing the Mac clock.
const assert=require('node:assert/strict');
const fs=require('node:fs'),vm=require('node:vm'),events=require('node:events');
const {validate}=require('./receiver.cjs');
const sample='router_uptime_seconds 123.01\nrouter_collector_errors 0\nnode_load1 0.15\n';
for(const bad of [sample+sample,sample+'up 0\n',sample+'node_load5{job="foo"} 1\n',sample+'node_load5 NaN\n','']) assert.equal(validate(bad),null);
let now=123456000,ports={};
const mod={exports:{}};
function mock(id){
  if(id==='node:fs')return {readFileSync:()=> 'a'.repeat(64)};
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
assert.equal(call(sample.repeat(500)).code,413);
assert.equal(call(sample+sample).code,400);
assert.equal(call(sample).code,204);
now+=30000;
assert.equal(call(sample).code,204);
assert.match(call().body,/ax18_push_interval_seconds 30.000/);
now+=75000;
assert.match(call().body,/node_load1 0.15/);
now+=1;
assert.match(call().body,/ax18_snapshot_fresh 0/);
assert.doesNotMatch(call().body,/node_load1/);
assert.equal(call(sample).code,204);
assert.match(call().body,/ax18_snapshot_fresh 1/);
console.log('PASS: address, auth, payload, cadence, expiry, recovery');
