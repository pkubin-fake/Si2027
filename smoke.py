"""Run under xvfb-run; isolated local match, no SSH or DMA."""
from pathlib import Path
import json,time,subprocess,os,tempfile,socket
root=Path(__file__).resolve().parent
os.chdir(root)
with tempfile.TemporaryDirectory() as td:
    t=Path(td)
    cfg=json.loads(Path('config.json').read_text())
    cfg['mode']='duel'
    for p in cfg['players']:
        p.update(network='campus',dma_allowed=False,osd669=False)
        with socket.socket() as sock:
            sock.bind(('127.0.0.1',0))
            p['input_port']=sock.getsockname()[1]
    for k in cfg['assets']:cfg['assets'][k]=str(root/cfg['assets'][k])
    (t/'config.json').write_text(json.dumps(cfg))
    (t/'release').symlink_to(root/'release',target_is_directory=True)
    (t/'server.py').write_text(Path('server.py').read_text().replace('/tmp/bfps-duel-',td+'/bfps-duel-'))
    srv=subprocess.Popen(['python3',str(t/'server.py')])
    try:
        for i in range(100):
            time.sleep(.5)
            log=t/'runtime/server.log'
            if log.exists():
                lines=log.read_text(errors='replace').splitlines()
                if all(any('WORLD DUEL_JOIN slot='+str(n) in line for line in lines) for n in (1,2)) and all(any('P%d '%n in l and 'REMOTE_HOST_RENDERER' in l for l in lines) for n in (1,2)):
                    print('PASS: two independent renderers started')
                    break
            if srv.poll()!=None:raise RuntimeError('server exited')
        else:raise TimeoutError('renderers not ready')
    finally:
        (t/'runtime').mkdir(exist_ok=True)
        (t/'runtime/stop.requested').write_text('stop')
        srv.wait(timeout=35)
        if log.exists():print('\n'.join(log.read_text(errors='replace').splitlines()[-10:]))
