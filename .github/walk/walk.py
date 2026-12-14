from record import *
def load(tag):
 global g
 g=Game(tag)
 shutil.copytree(D/'main-evac/config', g.home/'config',dirs_exist_ok=True)
 shutil.copytree(D/'main-evac/save', g.home/'save')
 mod=g.home/'mods/bench_shift'
 mod.mkdir(parents=True)
 shutil.copy(D/'modinfo.json',mod)
 lua=(D/'mod.ref.lua').read_text()
 if "border" not in tag: lua=lua.replace('12 + 11','12 + 5')
 (mod/'preload.lua').write_text(lua)
 for f in (g.home/'save').glob('*/mods.json'):
    f.write_text(json.dumps(json.loads(f.read_text())+['bench_shift']))
 if "loop" in tag:
    lua=lua.replace("local q = TripointBubMs.new(x, p.y, p.z)", "for _, y in ipairs({p.y, p.y + 1}) do\n    local q = TripointBubMs.new(x, y, p.z)").replace("here:set_furn_at(q, no_furn)", "here:set_furn_at(q, no_furn)\n    end")
    (mod/"preload.lua").write_text(lua)
 g.launch()
 g.wait(r'» .* \(1\)')
 g.send('\r')
 g.wait('Load character from')
 g.send('\r')
 g.wait(r'Safe *:')
 g.send('!')
 g.wait(r'Safe *: *Off')
 print(g.text(),flush=True)
def move(n):
 begin=now()
 before=g.text()
 blocks=[]
 g.send("ljhk"*(n//4) if "loop" in g.tag else "lh"*(n//2))
 while select.select([g.fd],[],[],2.5)[0]:
    b=os.read(g.fd,65536)
    assert b
    blocks.append(b)
    stop=now()
    if stop-begin>180:raise RuntimeError('walk too long')
 g.stream.feed(b''.join(blocks))
 g.save()
 print(g.text(),flush=True)
 print('DURATION',stop-begin,flush=True)
 print('TIMES',re.findall(r'Time *: *([0-9:]+ [AP]M)',before+g.text()),flush=True)
 (g.home/'window.json').write_text(json.dumps([begin-g.t0,stop-g.t0]))
def close():
 g.send('S')
 g.wait('Save and quit')
 g.send('Y')
 g.wait(r'\[New Game\]|Load Game')
 try:g.exit()
 except EOFError:print(os.waitpid(g.pid,0))
if __name__=='__main__':
 load(sys.argv[1]);move(int(sys.argv[2]));close()
