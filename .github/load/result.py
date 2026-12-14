import csv,json,statistics
from pathlib import Path
times={}
positions=set()
with open('timings.csv','w',newline='') as f:
 w=csv.writer(f,lineterminator='\n')
 w.writerow(['round','version','elapsed_s','turn','x','y','z'])
 for side in ['base','head','combined']:
  ds=[]
  for i in range(1,6):
   tag=f'{side}-load-{i}'
   assert Path(tag+'.done').exists()
   a,b=json.loads(Path(tag,'window.json').read_text())
   state=json.loads(next(Path(tag).glob('save/*/*.sav')).read_text().split('\n',1)[1])
   pos=state['player']['abs_pos']
   positions.add((state['turn'],*pos))
   assert 'exit (' in Path(tag+'.log').read_text()
   ds.append(b-a)
   w.writerow([i,side,b-a,state['turn'],*pos])
  times[side]=statistics.median(ds)
  print(side,ds,times[side])
assert len(positions)==1,positions
print(positions,times['base']/times['head'],1-times['head']/times['base'])
