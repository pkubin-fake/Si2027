from pathlib import Path
import socket,struct,zlib,time,sys
d=Path('/dev/shm/osd669/hw')
s=socket.socket(socket.AF_UNIX)
s.settimeout(8)
s.connect(str(d/'osd16.sock'))
mesh='mesh' in sys.argv
for n in (range(1,9) if mesh else range(10001,10004)):
 q=Path(str(n)+'.scene').read_bytes()
 assert len(q)==4096 and zlib.crc32(q[:-4])==int.from_bytes(q[-4:],'little')
 s.sendall(q)
 ack=s.recv(4096,socket.MSG_WAITALL)
 assert len(ack)==4096 and ack[8:12]==q[8:12] and zlib.crc32(ack[:-4])==int.from_bytes(ack[-4:],'little') and struct.unpack_from('<I',ack,16)[0]==0x48573136
 b=(d/('slot-'+str(n%32))).read_bytes()[16:]
 Path(str(n)+'.readback').write_bytes(b)
 assert b==Path(str(n)+('.expected' if mesh else '.raw')).read_bytes(),n
 print('MATCH',n,b[:4],int.from_bytes(ack[12:16],'little'),hex(zlib.crc32(b[:-4])))
