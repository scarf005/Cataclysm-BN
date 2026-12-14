from record import *
tag=sys.argv[1]
g=Game(tag)
shutil.copytree(D/'base-evac/config', g.home/'config',dirs_exist_ok=True)
shutil.copytree(D/'base-evac/save', g.home/'save')
g.launch()
g.wait(r'» .* \(1\)')
g.send('\r')
g.wait('Load character from')
g.send('\r')
payload=[]
while select.select([g.fd],[],[],4)[0]:
 b=os.read(g.fd,65536)
 assert b
 payload.append(b)
 assert sum(map(len,payload)) < 5000000
g.stream.feed(b''.join(payload))
g.save()
print(g.text(),flush=True)
assert re.search('Safe *:',g.text())
g.send('S')
g.wait('Save and quit')
g.send('Y')
g.wait(r'\[New Game\]|Load Game')
try:g.exit()
except EOFError: print("exit", os.waitpid(g.pid,0))
ev=[json.loads(x) for x in Path(D,tag+'.cast').read_text().splitlines()[1:]]
last=next(i for i,(_,_,s) in enumerate(ev) if 'Safe :' in s)
start=next(i for i,(t,k,s) in enumerate(ev) if 'Loading files' in s or 'Loading ' in s)
while start>0 and ev[start][0]-ev[start-1][0]<.12:start-=1
stop=next(i for i in range(last,len(ev)-1) if ev[i+1][0]-ev[i][0]>2)
assert 0 < start < last <= stop
a,b=ev[start][0],ev[stop][0]
assert 'ERROR' not in (g.home/'config/debug.log').read_text()
print(tag,a,b,b-a)
(g.home/'window.json').write_text(json.dumps([a,b]))
