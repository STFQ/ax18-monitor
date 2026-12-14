import sys,json,urllib.request as u,urllib.parse as url,math,time
client=u.build_opener(u.ProxyHandler({}))
base='http://127.0.0.1:3308/api/'
def get(path):
    return json.load(client.open(base+path,timeout=6))
def query_signatures(dashboard):
    return [(p['id'], p.get('targets', [])) for p in dashboard['panels']]
d=json.load(open('ax18-router.json'))
if 'live' in sys.argv:
    x=get('dashboards/uid/'+d['uid'])
    print(x['meta']['url'],x['meta']['provisioned'])
    assert query_signatures(d)==query_signatures(x['dashboard'])
    d=x['dashboard']
def optional_probe(query):
    return any(name in query for name in (
        'router_net_outage_start_', 'router_net_outage_end_', 'router_net_outage_duration_',
        'router_net_zerotier_peer_', 'router_net_ping_rtt_', 'router_net_https_phase_',
        'router_net_dns_duration_', 'router_net_link_up',
    )) or ('router_net_' in query and ('target="lan"' in query or 'check="lan_tcp"' in query))

total=empty=0
seconds_targets=[]
for panel in d['panels']:
    for t in panel.get('targets',[]):
        if t['datasource']['uid'] == 'ax18-seconds-sqlite':
            seconds_targets.append(dict(t,refId=f'S{len(seconds_targets)}'))
            continue
        try:
            res=get('datasources/proxy/uid/live-studio-prometheus/api/v1/query?'+url.urlencode(dict(query=t['expr'])))['data']['result']
            if not res and optional_probe(t['expr']):
                empty+=1
                continue
            assert res and all(math.isfinite(float(i['value'][1])) for i in res)
            total+=1
            if panel['type']=='stat':print(panel['title'],[i['value'][1] for i in res])
        except Exception as e:
            print('FAIL',t['expr'],repr(e),getattr(e,'read',lambda:b'')()[:300])
            sys.exit(1)
print('Verified',total,'queries with values and',empty,'optional queries without data')
if seconds_targets:
    end=int(time.time())*1000
    body=json.dumps({'from':str(end-120000),'to':str(end),'queries':seconds_targets}).encode()
    request=u.Request(base+'ds/query',data=body,headers={'Content-Type':'application/json'})
    results=json.load(client.open(request,timeout=10))['results']
    for t in seconds_targets:
        result=results[t['refId']]
        assert not result.get('error'), result.get('error')
        frames=result['frames']
        assert frames and frames[0]['schema']['fields'][0]['type']=='time'
        timestamps,*metrics=frames[0]['data']['values']
        assert timestamps==list(range(end-120000,end+1,1000)), timestamps[:3]
        assert any(value is not None for series in metrics for value in series), t['queryText']
    print('Verified',len(seconds_targets),'SQLite Grafana queries on a 1-second grid')
