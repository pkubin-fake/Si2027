"""One authoritative duel world, two independent GPU views; run in WSL."""
import argparse
import fcntl
import json
import os
import pathlib
import re
import selectors
import shutil
import signal
import socket
import subprocess
import threading
import time

ROOT = pathlib.Path(__file__).resolve().parent
RUN = ROOT / 'runtime'
RUN.mkdir(exist_ok=True)
args = argparse.ArgumentParser()
args.add_argument('--config', default=str(ROOT / 'config.json'))
ARGS = args.parse_args()
CONFIG = json.loads(pathlib.Path(ARGS.config).read_text(encoding='utf-8-sig'))
PROFILE = CONFIG['profiles'][CONFIG['profile']]
if CONFIG.get('mode','duel') not in ('solo','duel'):
    raise SystemExit('Invalid game mode')
SOLO = CONFIG.get('mode','duel') == 'solo'
# A campus match shares one version of the map and combat logic.
CAMPUS17 = any(player.get("network") == "campus" for player in CONFIG["players"])
MATCH_BIN = ROOT / 'release'
board_enabled = bool(CONFIG['players'][0].get('osd669'))
if board_enabled != bool(CONFIG['players'][0].get('dma_allowed')):
    raise SystemExit('Inconsistent 0669 configuration')
os.environ['FPS_BOARD_ASSIST']='1' if board_enabled else '0'
PLAYERS = sorted(CONFIG['players'],key=lambda player: player['id'])

if sorted(p['id'] for p in PLAYERS) != [1, 2]:
    raise SystemExit('Exactly two unique player slots are required')
if next(p for p in PLAYERS if p['id'] == 2).get('dma_allowed'):
    raise SystemExit('Player 2 must not use DMA')
for p in (PLAYERS[:1] if SOLO else PLAYERS):
    for key in ('input_port', 'video_port', 'local_video_port', 'local_dma_port', 'remote_video_port', 'remote_control_port'):
        if not 1024 <= int(p[key]) <= 65535:
            raise SystemExit('Invalid port: ' + key)
if len({p['input_port'] for p in PLAYERS}) != 2:
    raise SystemExit('Input ports must be distinct')

LOCK = open(RUN / 'server.lock', 'w')
try:
    fcntl.flock(LOCK, fcntl.LOCK_EX | fcntl.LOCK_NB)
except BlockingIOError:
    raise SystemExit('Duel server is already running')
STOP = threading.Event()
for sig in (signal.SIGTERM, signal.SIGINT):
    signal.signal(sig, lambda *_: STOP.set())
state_lock = threading.Lock()
log_lock = threading.Lock()
state = dict(version='3.5.0', state='starting', phase='waiting', message='正在启动游戏',
             mode='solo' if SOLO else 'duel', profile=CONFIG['profile'], players={str(p['id']): dict(id=p['id'], name=p['name'],
             host_fps=0, sent_fps=0, client_fps=0, control_ms=0, dma_allowed=bool(p['id'] == 1 and p.get('dma_allowed')),
             dma=False, renderer='', hp=100, kills=0, connected=False, status='等待连接') for p in PLAYERS})

def log(message):
    with log_lock:
        path = RUN / 'server.log'
        if path.exists() and path.stat().st_size > 2_000_000:
            path.replace(RUN / 'server.previous.log')
        with path.open('a', encoding='utf-8') as out:
            out.write(time.strftime('%H:%M:%S ') + message.rstrip() + '\n')

def save(player=None, **values):
    with state_lock:
        if player is None:
            state.update(values)
        else:
            state['players'][str(player)].update(values)
        state['updated'] = time.time()
        temporary = RUN / 'status.tmp'
        temporary.write_text(json.dumps(state, ensure_ascii=False), encoding='utf-8')
        try:
            temporary.replace(RUN / 'status.json')
        except PermissionError:
            pass

def path_in_wsl(path):
    if not path.startswith("/") and ":" not in path: return str(ROOT / path)
    return '/mnt/' + path[0].lower() + path[2:].replace('\\', '/') if len(path)>2 and path[1]==':' else path

if PLAYERS[0].get('osd669'):
    import tempfile, atexit
    layer_root=pathlib.Path(tempfile.mkdtemp(prefix='bfps-osd669-'))
    (layer_root/'hw').mkdir(mode=0o700)
    atexit.register(shutil.rmtree,layer_root,ignore_errors=True)

def socket_path(player, kind):
    if player==1 and kind=='dma' and PLAYERS[0].get('osd669'):
        return str(layer_root/'hw'/'osd16.sock')
    return f'/tmp/bfps-duel-p{player}-{kind}.sock'

def terminate(process):
    if process and process.poll() is None:
        process.terminate()
        try:
            process.wait(timeout=4)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()

def bridge_peer(local, port):
    remote = None
    try:
        remote = socket.create_connection(('127.0.0.1', port), timeout=3)
        local.settimeout(3)
        with selectors.DefaultSelector() as selector:
            selector.register(local, selectors.EVENT_READ, remote)
            selector.register(remote, selectors.EVENT_READ, local)
            while not STOP.is_set():
                for event, _ in selector.select(timeout=.5):
                    data = event.fileobj.recv(65536)
                    if not data:
                        return
                    event.data.sendall(data)
    except OSError as error:
        if not STOP.is_set():
            log('P1 DMA bridge unavailable: ' + str(error))
    finally:
        local.close()
        if remote:
            remote.close()

def bridge(player):
    # There is deliberately no player-2 listener, forward, or device access.
    if player['id'] != 1 or not player.get('dma_allowed'):
        return
    path = socket_path(1, 'dma')
    try:
        os.unlink(path)
    except FileNotFoundError:
        pass
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as listener:
        listener.bind(path)
        os.chmod(path, 0o600)
        listener.listen(2)
        listener.settimeout(.5)
        while not STOP.is_set():
            try:
                local, _ = listener.accept()
                threading.Thread(target=bridge_peer, args=(local, player['local_dma_port']), daemon=True).start()
            except socket.timeout:
                pass
    try:
        os.unlink(path)
    except FileNotFoundError:
        pass

def numbers(line):
    return {key: float(value) for key, value in re.findall(r'(\w+)=(-?[\d.]+)', line)}

def read_host(player, process, ready, client_seen):
    identity = player['id']
    for line in process.stderr:
        log(f'P{identity} ' + line)
        if 'REMOTE_HOST_RENDERER ' in line:
            save(identity, renderer=line.split('REMOTE_HOST_RENDERER ',1)[1].strip())
            ready.set()
        if 'REMOTE_INPUT_CONNECTED' in line:
            client_seen.set()
        elif 'REMOTE_INPUT_DISCONNECTED' in line:
            client_seen.clear()
        values = numbers(line)
        if 'REMOTE_HOST_STATS' in line:
            save(identity, host_fps=values.get('paint_fps',0), sent_fps=values.get('sent_fps',0))
        if 'STREAM_CLIENT_TELEMETRY' in line:
            fps = values.get('fps',0)
            if SOLO: save(phase='running' if fps>0 else 'waiting',message='单人训练')
            save(identity, client_fps=fps, control_ms=values.get('rtt',0), connected=fps>0,
                 status='客户端在线' if fps>0 else '等待香橙派客户端')
        if 'REMOTE_DMA_OK' in line and identity==1:
            save(identity, dma=True)
        if 'DMA_OVERLAY_TOGGLE enabled=0' in line:
            save(identity, dma=False)
        if 'DUEL_VIEW' in line:
            save(identity, world_tick=values.get('tick',0), phase_code=values.get('phase',0))
            phase={0:'waiting',1:'running',2:'paused',3:'finished'}.get(int(values.get('phase',0)),'waiting')
            save(phase=phase)
            for slot in (1,2):
                save(slot, hp=values.get(f'p{slot}_hp',100), kills=values.get(f'p{slot}_kills',0),
                     x=values.get(f'p{slot}_x',0), z=values.get(f'p{slot}_z',0))

def read_encoder(identity, process):
    for line in process.stderr:
        if line.strip():
            log(f'P{identity} ENCODER ' + line)

def read_world(process, ready, address):
    for line in process.stdout:
        log('WORLD ' + line)
        if line.startswith('LISTEN '):
            address['port'] = int(line.strip().rsplit(':',1)[1])
            ready.set()

def read_world_errors(process):
    for line in process.stderr:
        log('WORLD ' + line)
        if 'DUEL_STARTED' in line or 'DUEL_RESUMED' in line:
            save(phase='running', message='双人对战进行中')
        elif 'DUEL_PAUSED' in line:
            save(phase='paused', message='玩家掉线，等待重连')

def encoder_command(player):
    identity = player['id']
    destination = (f'tcp://127.0.0.1:{player["local_video_port"]}?tcp_nodelay=1'
                   if player.get('transport','tcp')=='tcp'
                   else f'udp://{player["ip"]}:{player["video_port"]}?pkt_size=1316&localaddr={CONFIG["host_ip"]}')
    campus = player.get('network') == 'campus'
    rate = (['-rc','cbr','-b:v','10M','-maxrate','10M','-bufsize','500k'] if campus else
            ['-rc','vbr','-cq',str(PROFILE['qp']),'-b:v','22M','-maxrate','32M','-bufsize','1100k'])
    # Rawvideo input must remain buffered: direct AVIO caused RGB byte misalignment.
    return ['ffmpeg','-hide_banner','-loglevel','warning','-nostdin','-filter_threads','1','-threads','1',
            '-f','rawvideo','-pixel_format','rgb24','-video_size',f'{PROFILE["width"]}x{PROFILE["height"]}',
            '-framerate',str(PROFILE['fps']),'-i','unix://'+socket_path(identity,'video'),'-vf','vflip,format=nv12',
            '-c:v','h264_nvenc','-gpu','0','-preset','p1','-tune','ull',*rate,
            '-g','15','-bf','0','-rc-lookahead','0','-zerolatency','1','-delay','0','-surfaces','2','-slices','4',
            '-forced-idr','1','-aud','1','-bsf:v','dump_extra=freq=keyframe','-vsync','0','-mpegts_flags','resend_headers',
            '-omit_video_pes_length','0','-flush_packets','1','-muxdelay','0','-muxpreload','0','-f','mpegts',destination]

def render_worker(player, world_port, epoch_stop):
    identity=player['id']
    env=os.environ.copy()
    env.update(QT_QPA_PLATFORM='xcb',MESA_D3D12_DEFAULT_ADAPTER_NAME='NVIDIA',QT_SCALE_FACTOR='1',
        FPS_REMOTE_RENDER='1',FPS_STREAM_OFFSCREEN='1' if CONFIG.get('offscreen_render',True) else '0',FPS_DUEL_SLOT='0' if SOLO else str(identity),FPS_STREAM_INPUT_PORT=str(player['input_port']),
        FPS_STREAM_VIRTUAL_DISPLAY='1' if CONFIG.get('verification_virtual_display') else '0',
        FPS_DIRECT_LONG_MAP='1' if CONFIG.get('map')=='industrial_road' else '0',
        FPS_DIRECT_DISTRICT_PREVIEW='1' if CONFIG.get('overview') else '0',
        FPS_STREAM_VIDEO_SOCKET=socket_path(identity,'video'),FPS_DIRECT_DMA_SOCKET=socket_path(identity,'dma'),
        FPS_DIRECT_DMA_ALLOWED='1' if identity==1 and player.get('dma_allowed') else '0',FPS_DIRECT_DMA_DEFAULT='0',
        FPS_STREAM_DIAGNOSTICS='1' if CONFIG.get('diagnostics') else '0',FPS_STREAM_FPS=str(PROFILE['fps']),
        FPS_STREAM_WIDTH=str(PROFILE['width']),FPS_STREAM_HEIGHT=str(PROFILE['height']),
        FPS_DIRECT_AUTO_CAPTURE='0',FPS_DIRECT_RENDER_INTERVAL_MS='6',FPS_SETTINGS_FILE=str(RUN/f'view-p{identity}.ini'))
    for key,variable in (('scene','FPS_DIRECT_SCENE_MESH'),('characters','FPS_DIRECT_CHARACTER_ROOT'),('rifle','FPS_DIRECT_RIFLE_DIR')):
        env[variable]=path_in_wsl(CONFIG['assets'][key])
    env['FPS_DIRECT_CHARACTER_NAME']=str(player.get('character',CONFIG.get('character','')))
    if CAMPUS17:
        env.update(FPS_JEEP_PREFIX=str(MATCH_BIN/'turn'), FPS_SKIP_ENTRY='0')
        for flag in ('JEEP_CAPTURE','OSD_PREVIEW_DIR','FPS_DIRECT_CAPTURE_PATH'):
            env.pop(flag,None)
    if identity==1 and player.get('osd669'):
        env.update(OSD16_MODE='hw',OSD16_LAB_DIR=str(layer_root))
    encode_env=env.copy()
    encode_env['LD_LIBRARY_PATH']='/usr/lib/wsl/lib:'+env.get('LD_LIBRARY_PATH','')
    host=encoder=None
    try:
        while not STOP.is_set() and not epoch_stop.is_set():
            save(identity, status='正在加载独立视角',client_fps=0,connected=False,dma=False)
            ready=threading.Event()
            client_seen=threading.Event()
            host=subprocess.Popen([str(MATCH_BIN/'fps_host'),'--server','127.0.0.1','--port',str(world_port)],
                env=env,stdout=subprocess.DEVNULL,stderr=subprocess.PIPE,text=True,bufsize=1)
            save(identity,host_pid=host.pid)
            threading.Thread(target=read_host,args=(player,host,ready,client_seen),daemon=True).start()
            deadline=time.monotonic()+40
            while not ready.wait(.1) and time.monotonic()<deadline and host.poll() is None and not STOP.is_set() and not epoch_stop.is_set():
                pass
            next_encoder=0
            if ready.is_set():
                while not STOP.wait(.2) and not epoch_stop.is_set() and host.poll() is None:
                    # The client opens control before waiting for video. Defer the
                    # first encoder until that connection exists; absent players
                    # otherwise restart a costly NVENC process every second.
                    if not client_seen.is_set() and encoder is not None:
                        terminate(encoder);encoder=None
                        save(identity,encoder_pid=0)
                    if client_seen.is_set() and (encoder is None or encoder.poll() is not None) and time.monotonic()>=next_encoder:
                        encoder=subprocess.Popen(encoder_command(player),env=encode_env,stdout=subprocess.DEVNULL,
                            stderr=subprocess.PIPE,text=True,bufsize=1)
                        save(identity,encoder_pid=encoder.pid)
                        threading.Thread(target=read_encoder,args=(identity,encoder),daemon=True).start()
                        next_encoder=time.monotonic()+1
            terminate(encoder);encoder=None
            terminate(host);host=None
            if not STOP.is_set() and not epoch_stop.is_set():
                save(identity,status='视角正在恢复',connected=False,client_fps=0)
                epoch_stop.wait(2)
    finally:
        terminate(encoder);terminate(host)
        save(identity,status='已停止',host_fps=0,sent_fps=0,client_fps=0,connected=False,dma=False)

def main():
    for key,path in CONFIG['assets'].items():
        if not pathlib.Path(path_in_wsl(path)).exists():
            save(state='error',message='缺少资源：'+key)
            return
    for p in (PLAYERS[:1] if SOLO else PLAYERS):
        threading.Thread(target=bridge,args=(p,),daemon=True).start()
    world=None
    try:
        while not STOP.is_set() and not (RUN/'stop.requested').exists():
            ready=threading.Event();address={};epoch_stop=threading.Event();workers=[]
            save(state='starting',phase='waiting',message='正在启动游戏')
            world=subprocess.Popen([str(MATCH_BIN/'fps_server')]+([] if SOLO else ['--duel'])+(['--long-map'] if CONFIG.get('map')=='industrial_road' else [])+['--bind','127.0.0.1','--port','0',
                '--minutes',str(CONFIG.get('round_minutes',3))],stdin=subprocess.DEVNULL,stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,text=True,bufsize=1)
            threading.Thread(target=read_world,args=(world,ready,address),daemon=True).start()
            threading.Thread(target=read_world_errors,args=(world,),daemon=True).start()
            if ready.wait(10) and not STOP.is_set():
                save(state='running',world_pid=world.pid,world_port=address['port'],message='单人训练' if SOLO else '等待两名玩家连接')
                for p in (PLAYERS[:1] if SOLO else PLAYERS):
                    thread=threading.Thread(target=render_worker,args=(p,address['port'],epoch_stop),daemon=True)
                    workers.append(thread);thread.start()
                while not STOP.wait(.5) and not (RUN/'stop.requested').exists() and world.poll() is None:
                    save()
            epoch_stop.set()
            for worker in workers:
                worker.join(timeout=10)
            terminate(world);world=None
            if not STOP.is_set() and not (RUN/'stop.requested').exists():
                save(state='reconnecting',phase='waiting',message='对战服务器正在恢复')
                STOP.wait(2)
    finally:
        STOP.set();terminate(world)
        save(state='stopped',phase='waiting',message='服务器已停止')
        log('Duel server stopped')

if __name__=='__main__':
    main()

