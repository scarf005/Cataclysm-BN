from pathlib import Path
import pyte,select,pty,os,sys,time,termios,fcntl,struct,shlex,json,re,shutil,subprocess
D=Path(__file__).parent.resolve()
ROOT=Path.cwd()
now=time.perf_counter
class Game:
 def __init__(self,tag):
    self.tag=tag
    self.home=D/tag
    (self.home/'config').mkdir(parents=True,exist_ok=False)
    (self.home/'config/preload.json').write_text('{"compute_acceleration":"cpu"}')
    (self.home/'config/options.json').write_text(json.dumps([{"name":k,"value":v} for k,v in {"COMPUTE_ACCELERATION":"cpu","USE_LANG":"en","AUTOSAVE":"false","REALITY_BUBBLE_SIZE":"6"}.items()]))
    self.bin=D/(tag.split('-')[0]+'-bn')
    self.screen=pyte.Screen(100,32)
    self.stream=pyte.ByteStream(self.screen)
 def launch(self):
    command=f'timeout --foreground -k 10s 600 {self.bin} --seed walking-test --userdir {self.home}/ --configdir {self.home}/config/'
    self.pid,self.fd=pty.fork()
    if not self.pid:
        os.chdir(ROOT)
        fcntl.ioctl(0,termios.TIOCSWINSZ,struct.pack("HHHH",32,100,0,0))
        os.environ.update(HOME=str(self.home), XDG_CONFIG_HOME=str(self.home/'cfg'), XDG_DATA_HOME=str(self.home/'local'),XDG_CACHE_HOME=str(self.home/'cache'))
        os.execvp("asciinema", ["asciinema","rec","-q","-c",command,str(D/(self.tag+'.cast'))])
    self.t0=now()
 def send(self,b):
    os.write(self.fd,b.encode())
 def receive(self,timeout):
    if not select.select([self.fd],[],[],max(timeout,0))[0]:return False
    try: block=os.read(self.fd,65536)
    except OSError: block=b''
    if not block:raise EOFError(self.text())
    self.stream.feed(block)
    return True
 def text(self):
    return '\n'.join(self.screen.display)
 def quiet(self,delta=.23):
    deadline=now()+80
    while self.receive(delta):
        if now()>deadline:raise TimeoutError(self.text())
    self.save()
 def wait(self,rx):
    end=now()+55
    while not re.search(rx,self.text()):
        if "Select your language" in self.text():self.send("1");self.quiet();continue
        self.save()
        if now()>end or not self.receive(end-now()):
            subprocess.run(["ps","-eo","pid,ppid,stat,wchan,comm"])
            raise TimeoutError(self.text())
    self.quiet()
    print(round(now()-self.t0,2),rx,flush=True)
 def save(self):
    (self.home/'screen.txt').write_text(self.text())
 def exit(self):
    self.send('q')
    self.quiet(.5)
    if 'quit' in self.text().lower():self.send('Y')
    try:self.wait(r'NEVER_MATCH_THIS')
    except EOFError:pass
    print('exit',os.waitpid(self.pid,0),flush=True)
def setup(tag):
 global g
 g=Game(tag)
 g.launch()
 g.wait(r'\[New Game\]')
 print(g.text(),flush=True)
 g.send('\x1bOB\x1bOB\r')
 g.wait(r'World Mods|Create World')
 print(g.text(),flush=True)
 if 'Create World' not in g.text():
    for i in range(6):
        if re.search('Finalize World',g.text()): break
        g.send('\t');g.quiet()
 for i in range(5):
    if 'finished' in g.text():break
    g.send('f' if 'Create World' in g.text() else '\t');g.quiet()
 print(g.text(),flush=True)
 g.send('Y')
 g.wait('OVERVIEW|SUMMARY')
 for i in range(8):
    if re.search(r'<.SCENARIO.>',g.text()): break
    g.send('\x1b[Z');g.quiet()
 print(g.text(),flush=True)
 g.send('/');g.quiet()
 g.send('Evacuee\r')
 g.wait(r'Scenario Evacuee cost')
 g.send('\r');g.quiet()
 for i in range(14):
    if 'finished' in g.text():break
    g.send('Y' if 'Remaining points' in g.text() else '\t');g.quiet()
 print(g.text(),flush=True)
 g.send('Y')
 g.wait(r'Safe *:')
 print(g.text(),flush=True)
 g.send('S')
 g.wait('Save and quit')
 g.send('Y')
 g.wait(r'\[New Game\]|Load Game')
 try:g.exit()
 except EOFError:print(os.waitpid(g.pid,0))
if __name__=='__main__':setup(sys.argv[1])
