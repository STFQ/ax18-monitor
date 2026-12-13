import sys,json,urllib.request as u,urllib.parse as url,math
client=u.build_opener(u.ProxyHandler({}))
base='http://127.0.0.1:3308/api/'
def get(path):
    return json.load(client.open(base+path,timeout=6))
d=json.load(open('ax18-router.json'))
if 'live' in sys.argv:
    x=get('dashboards/uid/'+d['uid'])
    print(x['meta']['url'],x['meta']['provisioned'])
    assert [[t['expr'] for t in p.get('targets',[])] for p in d['panels']]==[[t['expr'] for t in p.get('targets',[])] for p in x['dashboard']['panels']]
    d=x['dashboard']
total=0
for panel in d['panels']:
    for t in panel.get('targets',[]):
        try:
            res=get('datasources/proxy/uid/live-studio-prometheus/api/v1/query?'+url.urlencode(dict(query=t['expr'])))['data']['result']
            assert res and all(math.isfinite(float(i['value'][1])) for i in res)
            total+=1
            if panel['type']=='stat':print(panel['title'],[i['value'][1] for i in res])
        except Exception as e:
            print('FAIL',t['expr'],repr(e),getattr(e,'read',lambda:b'')()[:300])
            sys.exit(1)
print('Verified',total,'queries')
