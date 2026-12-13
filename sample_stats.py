from urllib.request import build_opener,ProxyHandler
from urllib.parse import urlencode
import json,statistics
client=build_opener(ProxyHandler({}))
def query(expr):
    return json.load(client.open('http://127.0.0.1:9090/api/v1/query?'+urlencode(dict(query=expr))))['data']['result']
def window(name):
    return [float(x[1]) for x in query(name+'{job="ax18-router"}[15m]')[0]['values']]
ts=sorted(set(t for t in window('ax18_last_push_timestamp_seconds') if t>0))
diffs=[round(b-a,3) for a,b in zip(ts,ts[1:])]
print('samples',len(ts),'intervals',diffs,'mean',round(statistics.mean(diffs),3))
d=window('router_collector_duration_seconds')
print('collection ms avg',round(statistics.mean(d)*1000,3),'max',max(d)*1000,'errors max',max(window('router_collector_errors')))
for n in ['up','scrape_samples_scraped','scrape_duration_seconds','ax18_pushes_total','ax18_snapshot_fresh','ax18_push_interval_seconds']:
 print(n,[(s['metric']['job'],s['value'][1]) for s in query(n)])
