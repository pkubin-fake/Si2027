import os,socket,struct,zlib,time,sys
from pathlib import Path
hw=Path('/dev/shm/osd669/hw')
endpoint=Path('/dev/shm/osd669/assist/osd16.sock')
def u(b,i):return struct.unpack_from('<I',b,i)[0]
def put(b,i,v):struct.pack_into('<I',b,i,v)
def seal(b):put(b,4092,zlib.crc32(b[:4092]));return b
def check(t):
 if not t:raise ValueError('invalid DMA response or command')
def read(s):
 b=bytearray()
 while len(b)<4096:
  r=s.recv(4096-len(b))
  if not r:raise EOFError
  b+=r
 check(zlib.crc32(b[:4092])==u(b,4092))
 return b
def run(s,q):
 n=u(q,8)
 s.sendall(seal(q))
 a=read(s)
 check(a[:12]==q[:12] and u(a,16)==0x48573136)
 b=(hw/('slot-'+str(n%32))).read_bytes()[16:]
 check(len(b)==4096 and b[:4]==b'EDG4' and b[4064:4068]==b'END4' and u(b,4)==u(b,4068)==n and u(b,8)==u(q,12) and u(b,4072)==u(q,4092) and u(b,4092)==zlib.crc32(b[:4092]))
 rows=[]
 for i in range(u(b,8)):
  r=128+i*32
  if not any(b[r:r+32]):continue
  check(b[r+31]==165 and u(b,r+8)==u(q,r+4))
  rows.append((r,u(b,r+8),struct.unpack_from('<H',b,r)[0]))
 check(len(rows)==u(a,12))
 return a,rows
def process(q):
 check(q[:8]==b'DMEO\x01\0\0\0' and u(q,8) and u(q,12)<=19 and not u(q,16) and q[20:24]==b'FIN4')
 mode,scope,zone=q[28:31]
 check(mode<=2 and scope<=2 and zone<=1)
 with socket.socket(socket.AF_UNIX) as s:
  s.settimeout(.4);s.connect(str(hw/'osd16.sock'))
  if not mode:return run(s,q)[0]
  eye=struct.unpack_from('<iii',q,48)
  original=u(q,8)
  combined=mode==1 and q[31]==1
  if combined:
   # Reserve the original video tag for the camera-projected silhouette.
   run(s,q)
   put(q,8,((original+1)&0xffffffff) or 1)
   for i in range(u(q,12)):
    off=128+32*i
    if q[off] in (1,2):
     aim=struct.unpack_from('<iii',q,off+20)
     struct.pack_into('<hhh',q,off+8,*(max(-32768,min(32767,round(k/4))) for k in aim))
  if mode==2 or scope>0:q[32:96]=bytes(64)
  if mode==2 or scope==2:
   q[96:128]=bytes(32);put(q,104,20480)
  q[736:4064]=bytes(3328)
  a,rows=run(s,q)
  a[20:4092]=bytes(4072)
  put(a,12,int(bool(rows)))
  a[20:24]=b'AIM1';a[29]=mode;a[30]=zone
  put(a,8,original)
  a[31]=int(combined)
  if not rows:return seal(a)
  # Only candidates returned by FIN4 are eligible. Compare squared Q8
  # distances from this frame's eye, with stable ties across packet reordering.
  def priority(row):
   off,actor,_=row
   x,y,z=struct.unpack_from('<iii',q,off+20)
   dx,dy,dz=x-eye[0],y-eye[1],z-eye[2]
   return (dx*dx+dy*dy+dz*dz,-q[off],actor)
  r,ident,_=min(rows,key=priority)
  target=struct.unpack_from('<iii',q,r+20)
  # FIN4 X = 640 + (32*target - 32*eye)*640/20480.
  # Split Q8 coordinates so each signed difference fits a projection.
  v=bytearray(4096);v[:24]=q[:24];put(v,8,(u(q,8)+1)&0xffffffff or 1);put(v,12,6)
  struct.pack_into('<hh',v,32,32,-32);put(v,104,20480)
  for k,(t,e) in enumerate(zip(target,eye)):
   for j,(x,y) in enumerate(zip(divmod(t,256),divmod(e,256))):
    off=128+(2*k+j)*32
    v[off:off+20]=q[r:r+20]
    struct.pack_into('<hhh',v,off+8,x,y,0)
  _,vec=run(s,v)
  check(len(vec)==6 and all(id2==ident for _,id2,_ in vec))
  delta=[(vec[k][2]-640)*256+vec[k+1][2]-640 for k in (0,2,4)]
  struct.pack_into('<IBBBxiii',a,24,vec[0][1],q[r],mode,zone,*delta)
  a[31]=int(combined)
  return seal(a)
def serve():
 os.umask(0o077);endpoint.parent.mkdir(exist_ok=True,mode=0o700)
 with socket.socket(socket.AF_UNIX) as server:
  if endpoint.is_socket():endpoint.unlink()
  server.bind(str(endpoint));server.listen(2)
  while True:
   c,_=server.accept()
   with c:
    c.settimeout(5)
    try:
     while True:c.sendall(process(read(c)))
    except EOFError:pass
    except Exception as e:print(repr(e),flush=True)
if __name__=='__main__':serve()
