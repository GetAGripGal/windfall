import socket,sys,os,threading,array,mmap,tempfile,subprocess
paths=[p for p in sys.argv[2:]]
import _posixshmem
fd=_posixshmem.shm_open("/wfprobe.%d"%os.getpid(),os.O_RDWR|os.O_CREAT|os.O_EXCL,mode=0o600); os.ftruncate(fd,16384)
_posixshmem.shm_unlink("/wfprobe.%d"%os.getpid())
def give(c): c.sendmsg([b'x'],[(socket.SOL_SOCKET,socket.SCM_RIGHTS,array.array('i',[fd]))])
def serve(s):
    while True:
        c,_=s.accept(); give(c); keep.append(c)
keep=[]
for p in paths:
    os.makedirs(os.path.dirname(p),exist_ok=True)
    s=socket.socket(socket.AF_UNIX); 
    try: os.unlink(p)
    except FileNotFoundError: pass
    s.bind(p); os.chmod(p,0o666); s.listen(4); threading.Thread(target=serve,args=(s,),daemon=True).start()
a,b=socket.socketpair(); give(a); os.set_inheritable(b.fileno(),True)
print(subprocess.run([sys.argv[1]]+paths+['#%d'%b.fileno()],pass_fds=[b.fileno()],capture_output=True,text=True))
for p in paths: os.unlink(p)
