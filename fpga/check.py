from pathlib import Path
import tempfile, subprocess, os, zlib
os.chdir(Path(__file__).resolve().parent)
with tempfile.TemporaryDirectory() as d:
    exe=d+'/tb'
    subprocess.run(['iverilog','-g2012','-s','tb','-o',exe,'testbench.v','user_data_processor.v','h2c_payload_lane_adapter.v'],check=True)
    out=subprocess.check_output(['vvp',exe],input=Path('input.txt').read_bytes(),timeout=90).decode().splitlines()
assert len(out)==8*129,len(out)
for i in range(8):
    status,*words=out[i*129:(i+1)*129]
    buf=b''.join(bytes.fromhex(w)[::-1] for w in words)
    ref=Path(str(i+1)+'.expected').read_bytes()
    board=Path(str(i+1)+'.readback').read_bytes()
    scene=Path(str(i+1)+'.scene').read_bytes()
    assert status.endswith(' 1') and len(buf)==4096 and buf[:12]==b'EDG4'+scene[8:16]
    assert zlib.crc32(buf[:-4])==int.from_bytes(buf[-4:],'little')
    assert buf==ref==board,(i+1,len(ref),len(board))
    print('PASS',i+1,'RTL = reference = archived board capture',len(buf))
