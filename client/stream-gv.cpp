#include "osd_preview.h"
extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>
}
#include <SDL2/SDL.h>
#include <SDL2/SDL_syswm.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/XShm.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include <arpa/inet.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <chrono>
#include <atomic>
#include <mutex>
#include <condition_variable>
#include <thread>
#include <map>
#include <vector>
#include <algorithm>
#include <string>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <cstring>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif

static double now(){using namespace std::chrono;return duration<double,std::milli>(steady_clock::now().time_since_epoch()).count();}
static std::atomic<bool> stopping{false};
static void signalStop(int){stopping=true;}
static double percentile(std::vector<double> v,double p){if(v.empty())return 0;std::sort(v.begin(),v.end());return v[size_t((v.size()-1)*p)];}
static int settingInt(const char *key,int fallback){const char *v=getenv(key);return v?atoi(v):fallback;}
struct Video {
    std::string url=getenv("FPS_CLIENT_VIDEO_URL")?getenv("FPS_CLIENT_VIDEO_URL"):"udp://localhost:57460?fifo_size=8192&overrun_nonfatal=1&buffer_size=262144";
    std::mutex mutex;AVFrame *latest=nullptr;
    unsigned latestSession=0; // published under mutex with the actual frame
    std::atomic<unsigned> decoded{0},dropped{0},sessions{0};
    std::atomic<double> packetDeadline{0},lastFrame{0},decodeMs{0};
    ~Video(){av_frame_free(&latest);}
    static int interrupt(void *self){return stopping || now()>static_cast<Video*>(self)->packetDeadline;}
    void run(){
        while(!stopping){
            auto *format=avformat_alloc_context();format->interrupt_callback={interrupt,this};
            AVDictionary *options=nullptr;
            av_dict_set(&options,"fflags","nobuffer",0);av_dict_set(&options,"flags","low_delay",0);
            av_dict_set(&options,"probesize","32768",0);av_dict_set(&options,"analyzeduration","0",0);
            packetDeadline=now()+5000;
            int result=avformat_open_input(&format,url.c_str(),nullptr,&options);
            av_dict_free(&options);
            if(result>=0)result=avformat_find_stream_info(format,nullptr);
            int stream=result>=0?av_find_best_stream(format,AVMEDIA_TYPE_VIDEO,-1,-1,nullptr,0):-1;
            AVCodecContext *decoder=nullptr;AVPacket *packet=av_packet_alloc();AVFrame *frame=av_frame_alloc();
            if(stream>=0){
                auto *codec=avcodec_find_decoder(format->streams[stream]->codecpar->codec_id);
                decoder=avcodec_alloc_context3(codec);avcodec_parameters_to_context(decoder,format->streams[stream]->codecpar);
                decoder->thread_count=2;decoder->thread_type=FF_THREAD_SLICE;decoder->flags|=AV_CODEC_FLAG_LOW_DELAY;
                result=avcodec_open2(decoder,codec,nullptr);
                if(result>=0){
                    ++sessions;printf("STREAM_VIDEO_CONNECTED session=%u codec=%s\n",sessions.load(),codec->name);fflush(stdout);
                    packetDeadline=now()+3000;
                    while(!stopping && av_read_frame(format,packet)>=0){
                        packetDeadline=now()+3000;
                        const double start=now();
                        if(packet->stream_index==stream && avcodec_send_packet(decoder,packet)>=0){
                            while(avcodec_receive_frame(decoder,frame)>=0){
                                if(frame->format==AV_PIX_FMT_YUV420P || frame->format==AV_PIX_FMT_YUVJ420P){
                                    auto *ref=av_frame_clone(frame);
                                    if(ref){std::lock_guard<std::mutex> guard(mutex);if(latest){av_frame_free(&latest);++dropped;}latest=ref;latestSession=sessions.load();++decoded;lastFrame=now();decodeMs=now()-start;}
                                }
                            }
                        }
                        av_packet_unref(packet);
                    }
                }
            }
            av_packet_free(&packet);av_frame_free(&frame);avcodec_free_context(&decoder);avformat_close_input(&format);
            if(!stopping){printf("STREAM_VIDEO_RECONNECT\n");fflush(stdout);std::this_thread::sleep_for(std::chrono::milliseconds(250));}
        }
    }
};
// Common full-screen modes: fuse YUV conversion and 3:2 nearest scaling.
// Eight source pixels become twelve display pixels without an intermediate RGB
// buffer or scalar pixel loop. Other display sizes keep the libswscale fallback.
static bool convertNeon(AVFrame *frame,uint8_t *output,int width,int height,int pitch){
#if defined(__aarch64__)
    const bool same=width==frame->width&&height==frame->height;
    const bool threeTwo=width*2==frame->width*3&&height*2==frame->height*3;
    if((!same&&!threeTwo)||frame->width%8||frame->height%2||
       (frame->format!=AV_PIX_FMT_YUV420P&&frame->format!=AV_PIX_FMT_YUVJ420P))return false;
    const bool full=frame->color_range==AVCOL_RANGE_JPEG||frame->format==AV_PIX_FMT_YUVJ420P;
    const bool hd=frame->colorspace==AVCOL_SPC_BT709;
    const int yc=full?64:74,rc=full?(hd?101:90):(hd?115:102);
    const int gc1=full?(hd?12:22):(hd?14:25),gc2=full?(hd?30:46):(hd?34:52),bc=full?(hd?119:113):(hd?135:129);
    const uint8x16_t i0={0,1,2,3,0,1,2,3,4,5,6,7,8,9,10,11};
    const uint8x16_t i1={8,9,10,11,12,13,14,15,16,17,18,19,16,17,18,19};
    const uint8x16_t i2={20,21,22,23,24,25,26,27,24,25,26,27,28,29,30,31};
    for(int y=0;y<frame->height;++y){
        const uint8_t *Y=frame->data[0]+y*frame->linesize[0],*U=frame->data[1]+(y/2)*frame->linesize[1],*V=frame->data[2]+(y/2)*frame->linesize[2];
        const int first=same?y:(3*y+1)/2,last=same?y+1:(3*(y+1)+1)/2;
        uint8_t *row=output+first*pitch;
        for(int x=0;x<frame->width;x+=8){
            uint32_t up,vp;memcpy(&up,U+x/2,4);memcpy(&vp,V+x/2,4);
            auto u8=vreinterpret_u8_u32(vdup_n_u32(up)),v8=vreinterpret_u8_u32(vdup_n_u32(vp));
            const int16x8_t u=vsubq_s16(vreinterpretq_s16_u16(vmovl_u8(vzip_u8(u8,u8).val[0])),vdupq_n_s16(128));
            const int16x8_t v=vsubq_s16(vreinterpretq_s16_u16(vmovl_u8(vzip_u8(v8,v8).val[0])),vdupq_n_s16(128));
            const uint8x8_t luma=full?vld1_u8(Y+x):vqsub_u8(vld1_u8(Y+x),vdup_n_u8(16));
            const int16x8_t c=vaddq_s16(vmulq_n_s16(vreinterpretq_s16_u16(vmovl_u8(luma)),yc),vdupq_n_s16(32));
            const uint8x8_t r=vqshrun_n_s16(vqaddq_s16(c,vmulq_n_s16(v,rc)),6);
            const uint8x8_t g=vqshrun_n_s16(vsubq_s16(vsubq_s16(c,vmulq_n_s16(u,gc1)),vmulq_n_s16(v,gc2)),6);
            const uint8x8_t b=vqshrun_n_s16(vqaddq_s16(c,vmulq_n_s16(u,bc)),6);
            const auto bg=vzip_u8(b,g),ra=vzip_u8(r,vdup_n_u8(255));
            const auto lo=vzip_u16(vreinterpret_u16_u8(bg.val[0]),vreinterpret_u16_u8(ra.val[0]));
            const auto hi=vzip_u16(vreinterpret_u16_u8(bg.val[1]),vreinterpret_u16_u8(ra.val[1]));
            const uint8x16x2_t pixels={{vreinterpretq_u8_u16(vcombine_u16(lo.val[0],lo.val[1])),vreinterpretq_u8_u16(vcombine_u16(hi.val[0],hi.val[1]))}};
            uint8_t *dest=row+(same?x:x*3/2)*4;
            if(same){vst1q_u8(dest,pixels.val[0]);vst1q_u8(dest+16,pixels.val[1]);}
            else {vst1q_u8(dest,vqtbl2q_u8(pixels,i0));vst1q_u8(dest+16,vqtbl2q_u8(pixels,i1));vst1q_u8(dest+32,vqtbl2q_u8(pixels,i2));}
        }
        for(int duplicate=first+1;duplicate<last;++duplicate)memcpy(output+duplicate*pitch,row,width*4);
    }
    return true;
#else
    return false;
#endif
}
// One persistent worker converts one half while the UI thread converts the
// other. Each half begins on an even luma row, keeping YUV420 chroma aligned.
// Wait before presenting/freeing the frame: no buffer can be used after release.
struct ParallelScaler {
    struct Job { AVFrame frame{};uint8_t *output=nullptr;int width=0,height=0,pitch=0; } job;
    std::mutex mutex;std::condition_variable request,completed;std::thread worker;
    bool pending=false,done=false,finish=false;
    ~ParallelScaler(){
        if(worker.joinable()){{std::lock_guard<std::mutex> guard(mutex);finish=true;}request.notify_one();worker.join();}
    }
    bool convert(AVFrame *frame,uint8_t *output,int width,int height,int pitch){
        if(settingInt("FPS_CLIENT_NEON_THREADS",2)<2)return convertNeon(frame,output,width,height,pitch);
        const bool same=width==frame->width&&height==frame->height;
        const bool scaled=width*2==frame->width*3&&height*2==frame->height*3;
#if defined(__aarch64__)
        if((!same&&!scaled)||frame->width%8||frame->height%4||
           (frame->format!=AV_PIX_FMT_YUV420P&&frame->format!=AV_PIX_FMT_YUVJ420P))return false;
#else
        return false;
#endif
        if(!worker.joinable())worker=std::thread([this]{
            std::unique_lock<std::mutex> lock(mutex);
            while(true){
                request.wait(lock,[this]{return pending||finish;});if(finish)return;
                Job work=job;pending=false;lock.unlock();
                convertNeon(&work.frame,work.output,work.width,work.height,work.pitch);
                lock.lock();done=true;completed.notify_one();
            }
        });
        const int half=frame->height/2,outHalf=same?half:half*3/2;
        AVFrame upper=*frame,lower=*frame;upper.height=half;lower.height-=half;
        lower.data[0]+=half*frame->linesize[0];
        lower.data[1]+=(half/2)*frame->linesize[1];lower.data[2]+=(half/2)*frame->linesize[2];
        {
            std::lock_guard<std::mutex> lock(mutex);
            job={upper,output,width,outHalf,pitch};done=false;pending=true;
        }
        request.notify_one();
        convertNeon(&lower,output+outHalf*pitch,width,height-outHalf,pitch);
        std::unique_lock<std::mutex> lock(mutex);completed.wait(lock,[this]{return done;});
        return true;
    }
};
// Convert/scale with ARM SIMD, then submit the shared image directly to Xorg.
// SDL still owns the window and all input. Synchronous completion prevents the
// producer from overwriting pixels that Xorg has not consumed yet.
static osd::View overlay;
static osd::Bytes currentTile{};
static bool showTile=false;
struct SharedPresenter {
    Display *display=nullptr; Window window=0; GC gc=nullptr;
    XImage *image=nullptr; XShmSegmentInfo shm{};
    SwsContext *scale=nullptr; bool attached=false;ParallelScaler scaler;
    bool initialize(SDL_Window *sdl,int width,int height){
        const char *mode=getenv("FPS_CLIENT_PRESENT");
        if(mode && std::string(mode)=="sdl")return false;
        SDL_SysWMinfo info{};SDL_VERSION(&info.version);
        if(!SDL_GetWindowWMInfo(sdl,&info)||info.subsystem!=SDL_SYSWM_X11)return false;
        display=XOpenDisplay(DisplayString(info.info.x11.display));window=info.info.x11.window;
        if(!display||!XShmQueryExtension(display)){close();return false;}
        XWindowAttributes attrs{};XGetWindowAttributes(display,window,&attrs);
        image=XShmCreateImage(display,attrs.visual,attrs.depth,ZPixmap,nullptr,&shm,width,height);
        if(!image||image->bits_per_pixel!=32||image->byte_order!=LSBFirst||
           image->red_mask!=0xff0000||image->green_mask!=0xff00||image->blue_mask!=0xff){close();return false;}
        shm.shmid=shmget(IPC_PRIVATE,size_t(image->bytes_per_line)*height,IPC_CREAT|0600);
        if(shm.shmid<0){close();return false;}
        shm.shmaddr=static_cast<char*>(shmat(shm.shmid,nullptr,0));
        if(shm.shmaddr==reinterpret_cast<char*>(-1)){shm.shmaddr=nullptr;shmctl(shm.shmid,IPC_RMID,nullptr);close();return false;}
        image->data=shm.shmaddr;shm.readOnly=True;
        attached=XShmAttach(display,&shm);XSync(display,False);
        shmctl(shm.shmid,IPC_RMID,nullptr);
        if(!attached){close();return false;}
        gc=XCreateGC(display,window,0,nullptr);
        printf("STREAM_PRESENT backend=xshm-neon output=%dx%d\n",width,height);fflush(stdout);
        return true;
    }
    bool present(AVFrame *frame){
        if(!image)return false;
        const double convertedStart=now();
        if(!scaler.convert(frame,reinterpret_cast<uint8_t*>(image->data),image->width,image->height,image->bytes_per_line)){
            scale=sws_getCachedContext(scale,frame->width,frame->height,AVPixelFormat(frame->format),
                image->width,image->height,AV_PIX_FMT_BGR0,SWS_FAST_BILINEAR,nullptr,nullptr,nullptr);
            if(!scale)return false;
            const int colorspace=frame->colorspace==AVCOL_SPC_BT709?SWS_CS_ITU709:SWS_CS_ITU601;
            const int *table=sws_getCoefficients(colorspace);
            sws_setColorspaceDetails(scale,table,frame->color_range==AVCOL_RANGE_JPEG||frame->format==AV_PIX_FMT_YUVJ420P,table,1,0,1<<16,1<<16);
            uint8_t *data[]={reinterpret_cast<uint8_t*>(image->data),nullptr,nullptr,nullptr};
            int strides[]={image->bytes_per_line,0,0,0};
            sws_scale(scale,frame->data,frame->linesize,0,frame->height,data,strides);
        }
        const double convertedEnd=now();
        if(showTile)osd::bgra(currentTile,reinterpret_cast<uint8_t*>(image->data),image->width,image->height,image->bytes_per_line);
        if(showTile && overlay.source==osd::HwAck)osd::previewBgra(currentTile,reinterpret_cast<uint8_t*>(image->data),image->width,image->height,image->bytes_per_line);
        XShmPutImage(display,window,gc,image,0,0,0,0,image->width,image->height,False);
        XSync(display,False);
        static int count=0;static double convert=0,submit=0;convert+=convertedEnd-convertedStart;submit+=now()-convertedEnd;
        if(++count==120){printf("STREAM_PRESENT_COST convert_ms=%.3f submit_ms=%.3f\n",convert/count,submit/count);fflush(stdout);count=0;convert=submit=0;}
        return true;
    }
    bool snapshot(const std::string &path){
        if(!image)return false;
        auto *surface=SDL_CreateRGBSurfaceFrom(image->data,image->width,image->height,32,
            image->bytes_per_line,image->red_mask,image->green_mask,image->blue_mask,0);
        bool saved=surface&&SDL_SaveBMP(surface,path.c_str())==0;
        if(surface)SDL_FreeSurface(surface);
        return saved;
    }
    void close(){
        if(scale){sws_freeContext(scale);scale=nullptr;}
        if(display&&attached){XShmDetach(display,&shm);XSync(display,False);attached=false;}
        if(image){image->data=nullptr;XDestroyImage(image);image=nullptr;}
        if(shm.shmaddr){shmdt(shm.shmaddr);shm.shmaddr=nullptr;}
        if(display){if(gc)XFreeGC(display,gc);gc=nullptr;XCloseDisplay(display);display=nullptr;}
    }
    ~SharedPresenter(){close();}
};
struct Control {
    int port=settingInt("FPS_CLIENT_CONTROL_PORT",57461);
    int fd=-1;bool pending=false,online=false;double retry=0;std::string tx,rx;
    ~Control(){disconnect();}
    void disconnect(){if(fd>=0)::close(fd);fd=-1;online=false;pending=false;tx.clear();rx.clear();retry=now()+500;}
    void connect(){
        if(fd>=0 || now()<retry)return;
        fd=socket(AF_INET,SOCK_STREAM,0);if(fd<0){retry=now()+1000;return;}
        fcntl(fd,F_SETFL,O_NONBLOCK);int one=1;setsockopt(fd,IPPROTO_TCP,TCP_NODELAY,&one,sizeof(one));
        sockaddr_in address{};address.sin_family=AF_INET;address.sin_port=htons(port);address.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
        int r=::connect(fd,reinterpret_cast<sockaddr*>(&address),sizeof(address));
        if(r==0){online=true;printf("STREAM_CONTROL_CONNECTED\n");fflush(stdout);}
        else if(errno==EINPROGRESS)pending=true;else disconnect();
    }
    void write(const std::string &s){if(online){if(tx.size()<16384)tx+=s;else disconnect();}}
    template<class Callback> void pump(Callback callback){
        connect();if(fd<0)return;
        if(pending){
            fd_set writefds;FD_ZERO(&writefds);FD_SET(fd,&writefds);timeval t{};
            if(select(fd+1,nullptr,&writefds,nullptr,&t)>0){int error=0;socklen_t len=sizeof(error);getsockopt(fd,SOL_SOCKET,SO_ERROR,&error,&len);if(error){disconnect();return;}pending=false;online=true;printf("STREAM_CONTROL_CONNECTED\n");fflush(stdout);}
        }
        if(!online)return;
        if(!tx.empty()){int count=send(fd,tx.data(),tx.size(),MSG_NOSIGNAL);if(count>0)tx.erase(0,count);else if(errno!=EAGAIN&&errno!=EWOULDBLOCK){disconnect();return;}}
        char buffer[4096];int count;
        while((count=recv(fd,buffer,sizeof(buffer),0))>0){rx.append(buffer,count);if(rx.size()>32768){disconnect();return;}}
        if(count==0 || (count<0&&errno!=EAGAIN&&errno!=EWOULDBLOCK)){disconnect();return;}
        size_t n;while((n=rx.find('\n'))!=std::string::npos){auto line=rx.substr(0,n);rx.erase(0,n+1);callback(line);}
    }
};
struct UiFont {
    FT_Library library=nullptr;FT_Face face=nullptr;
    UiFont(){if(!FT_Init_FreeType(&library))FT_New_Face(library,"/usr/share/fonts/google-noto-cjk/NotoSansCJK-Regular.ttc",0,&face);}
    ~UiFont(){if(face)FT_Done_Face(face);if(library)FT_Done_FreeType(library);}
    void draw(SDL_Renderer *r,const std::string &text,int x,int y,int size,SDL_Color color){
        if(!face)return;FT_Set_Pixel_Sizes(face,0,size);
        for(size_t i=0;i<text.size();){
            unsigned c=(unsigned char)text[i++];if(c>=0xc0){int n=c<0xe0?1:c<0xf0?2:3;c&=(1<<(6-n))-1;while(n-- && i<text.size())c=(c<<6)|((unsigned char)text[i++]&63);}
            if(FT_Load_Char(face,c,FT_LOAD_RENDER))continue;auto &g=*face->glyph;auto &b=g.bitmap;
            if(b.width && b.rows){
                auto *surface=SDL_CreateRGBSurfaceWithFormat(0,b.width,b.rows,32,SDL_PIXELFORMAT_ARGB8888);
                auto *pixels=static_cast<unsigned*>(surface->pixels);
                for(unsigned row=0;row<b.rows;++row)for(unsigned col=0;col<b.width;++col)pixels[row*(surface->pitch/4)+col]=(unsigned(b.buffer[row*b.pitch+col])<<24)|(color.r<<16)|(color.g<<8)|color.b;
                auto *texture=SDL_CreateTextureFromSurface(r,surface);SDL_SetTextureBlendMode(texture,SDL_BLENDMODE_BLEND);
                SDL_Rect dest{x+g.bitmap_left,y+size-g.bitmap_top,int(b.width),int(b.rows)};SDL_RenderCopy(r,texture,nullptr,&dest);SDL_DestroyTexture(texture);SDL_FreeSurface(surface);
            }
            x+=g.advance.x>>6;
        }
    }
};
int main(int argc,char **argv){
    int seconds=0,slot=settingInt("FPS_PLAYER_SLOT",1);bool benchmark=false,autoplay=false,dma=false,exercise=false,windowed=false,noGrab=false;
    std::string snapshotPath;bool snapshotSaved=false,dmaAllowed=slot!=2;
    for(int i=1;i<argc;++i){std::string a=argv[i];if(a=="--seconds"&&i+1<argc)seconds=atoi(argv[++i]);else if(a=="--neon-threads"&&i+1<argc)setenv("FPS_CLIENT_NEON_THREADS",argv[++i],1);else if(a=="--present"&&i+1<argc)setenv("FPS_CLIENT_PRESENT",argv[++i],1);else if(a=="--benchmark")benchmark=true;else if(a=="--autoplay")autoplay=true;else if(a=="--dma")dma=true;else if(a=="--exercise-ui")exercise=true;else if(a=="--windowed")windowed=true;else if(a=="--no-grab")noGrab=true;else if(a=="--snapshot"&&i+1<argc)snapshotPath=argv[++i];else if(a=="--player"&&i+1<argc)slot=atoi(argv[++i]);}
    dmaAllowed=slot!=2;
    if(slot<1||slot>2){fprintf(stderr,"Invalid player slot\n");return 2;}
    signal(SIGINT,signalStop);signal(SIGTERM,signalStop);signal(SIGPIPE,SIG_IGN);
    av_log_set_level(AV_LOG_ERROR);avformat_network_init();
    if(SDL_Init(SDL_INIT_VIDEO|SDL_INIT_EVENTS|SDL_INIT_TIMER)){fprintf(stderr,"SDL: %s\n",SDL_GetError());return 2;}
    SDL_DisableScreenSaver();SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY,"0");
    auto *window=SDL_CreateWindow("BoundaryFPS Duel Client",SDL_WINDOWPOS_CENTERED,SDL_WINDOWPOS_CENTERED,1280,720,windowed?0:SDL_WINDOW_FULLSCREEN_DESKTOP);
    auto *renderer=SDL_CreateRenderer(window,-1,SDL_RENDERER_SOFTWARE);
    if(!window || !renderer){fprintf(stderr,"SDL display: %s\n",SDL_GetError());SDL_Quit();return 2;}
    UiFont font;Control control;Video video;std::thread decode([&]{video.run();});
    SDL_Texture *texture=nullptr;int width=0,height=0,outw=0,outh=0;SDL_GetRendererOutputSize(renderer,&outw,&outh);
    const char *layer=getenv("OSD16_MODE");
    if(layer && (!strcmp(layer,"sim")||!strcmp(layer,"hw")) && slot==1){
        overlay.dir=osd::privateDir(layer);
        overlay.source=!strcmp(layer,"sim")?osd::SimAck:osd::HwAck;
        if(overlay.dir<0){fprintf(stderr,"OSD directory unavailable\n");return 3;}
        printf("OSD_CLIENT %s\n",layer);
    }
    SharedPresenter presenter;bool fastPresent=presenter.initialize(window,outw,outh);
    if(!fastPresent){printf("STREAM_PRESENT backend=sdl-software\n");fflush(stdout);}
    bool captured=false,settings=false,hadStream=false,wasOnline=false,uiOpened=false,uiClosed=false,uiClicked=false,policyTested=false;
    int mask=0,buttons=0,dx=0,dy=0,mx=outw/2,my=outh/2;unsigned seq=0,probe=0,lastProbe=0,shown=0,markers=0;
    std::map<unsigned,double> probes,pings;std::vector<double> latencies,rtts,presents;
    double start=now(),firstDisplayed=0,nextState=start,nextProbe=start+1000,nextPing=start,report=start,lastWaiting=0,displayFps=0,rtt=0;
    unsigned intervalFrames=0;bool dmaSent=false;
    auto capture=[&](bool value){captured=value;mask=buttons=dx=dy=0;if(!noGrab){SDL_SetRelativeMouseMode(value?SDL_TRUE:SDL_FALSE);SDL_ShowCursor(value?SDL_DISABLE:SDL_ENABLE);}};
    auto sendkey=[&](int key){if(key=='P'&&!dmaAllowed){printf("STREAM_DMA_DISABLED player=%d\n",slot);fflush(stdout);return;}control.write("K "+std::to_string(key)+"\n");};
    auto receive=[&](const std::string &line){
        if(line.rfind("R ",0)==0){int allow=0,role=0;if(sscanf(line.c_str(),"R %d %d",&role,&allow)==2 && role>=1&&role<=2){slot=role;dmaAllowed=slot!=2&&allow;printf("STREAM_ROLE player=%d dma_allowed=%d\n",slot,dmaAllowed?1:0);fflush(stdout);}}
        if(line.rfind("A ",0)==0){unsigned id=strtoul(line.c_str()+2,nullptr,10);auto i=pings.find(id);if(i!=pings.end()){rtt=now()-i->second;rtts.push_back(rtt);pings.erase(i);}}
        if(line.rfind("U ",0)==0){settings=line.size()>2&&line[2]=='1';capture(!settings);printf("STREAM_SETTINGS visible=%d\n",settings?1:0);fflush(stdout);}
    };
    while(!stopping && (!seconds || now()-start<seconds*1000.)){
        control.pump(receive);
        if(wasOnline&&!control.online){capture(false);hadStream=false;settings=false;}
        wasOnline=control.online;
        const bool fresh=video.lastFrame>0 && now()-video.lastFrame<1000 && control.online;
        if(!fresh && captured){capture(false);hadStream=false;}
        if(fresh&&!hadStream){capture(!settings);hadStream=true;}
        auto sendState=[&](double current){
            int state=fresh?256|(captured?mask|128:0):0;
            control.write("S "+std::to_string(++seq)+" "+std::to_string(state)+" "+std::to_string(dx)+" "+std::to_string(dy)+" "+std::to_string(captured?buttons:0)+"\n");
            if(settings)control.write("M "+std::to_string(mx*10000/std::max(1,outw))+" "+std::to_string(my*10000/std::max(1,outh))+" "+std::to_string(buttons)+"\n");
            dx=dy=0;nextState=current+8;
        };
        SDL_Event event;
        while(SDL_PollEvent(&event)){
            if(event.type==SDL_QUIT){stopping=true;break;}
            if(event.type==SDL_WINDOWEVENT && event.window.event==SDL_WINDOWEVENT_FOCUS_LOST){capture(false);}
            if(event.type==SDL_MOUSEMOTION){mx=event.motion.x;my=event.motion.y;if(captured){dx+=event.motion.xrel;dy+=event.motion.yrel;}}
            if(event.type==SDL_MOUSEBUTTONDOWN || event.type==SDL_MOUSEBUTTONUP){
                bool down=event.type==SDL_MOUSEBUTTONDOWN;
                if(down&&!captured&&!settings&&fresh){capture(true);continue;}
                int bit=event.button.button==SDL_BUTTON_LEFT?1:event.button.button==SDL_BUTTON_RIGHT?2:0;
                if(down)buttons|=bit;else buttons&=~bit;
                // Keep down/up ordered even if both arrive in the same SDL batch.
                if(bit && fresh){sendState(now());control.pump(receive);}
            }
            if(event.type==SDL_KEYDOWN || event.type==SDL_KEYUP){
                bool down=event.type==SDL_KEYDOWN;auto k=event.key.keysym.sym;int bit=0;
                switch(k){case SDLK_w:bit=1;break;case SDLK_s:bit=2;break;case SDLK_a:bit=4;break;case SDLK_d:bit=8;break;case SDLK_SPACE:bit=16;break;case SDLK_r:bit=32;break;case SDLK_LSHIFT:case SDLK_RSHIFT:bit=64;break;}
                if(down&&captured)mask|=bit;else mask&=~bit;
                if(bit && captured && !event.key.repeat)sendState(now());
                if(down&&!event.key.repeat){
                    if(k==SDLK_F12){stopping=true;break;}
                    else if(k==SDLK_LALT||k==SDLK_RALT){capture(false);}
                    else if(k==SDLK_ESCAPE){capture(false);sendkey(0x01000000);}
                    else if(k>=SDLK_F6&&k<=SDLK_F9)sendkey(0x01000030+(k-SDLK_F1));
                    else if(settings && k==SDLK_RETURN)sendkey(0x01000004);else if(k==SDLK_g||k==SDLK_v||k==SDLK_f||k==SDLK_p||(k>=SDLK_1&&k<=SDLK_5))sendkey(k>=SDLK_a&&k<=SDLK_z?k-32:k);
                }
            }
        }
        double current=now(),t=(current-start)/1000.;
        if(exercise){
            if(t>5&&!policyTested&&slot==2&&control.online){control.write("K 80\n");policyTested=true;printf("STREAM_TEST_DMA_POLICY player=2\n");fflush(stdout);}
            if(t>3&&!uiOpened){sendkey(0x01000000);capture(false);uiOpened=true;}
            if(t>6&&!uiClicked){control.write("M 7000 4200 1\nM 7000 4200 0\n");uiClicked=true;}
            if(t>9&&!uiClosed){sendkey(0x01000000);uiClosed=true;}
        }
        if(autoplay&&captured){if(t>=12&&t<17){mask=8;buttons=1;}else if(t>=17&&t<22){mask=4;buttons=1;}else mask=buttons=0;}
        if(current>=nextState || ((dx||dy)&&current>=nextState-6))sendState(current);
        if(benchmark&&fresh&&current>=nextProbe){probes[++probe]=current;control.write("P "+std::to_string(probe)+"\n");nextProbe=current+500;}
        if(current>=nextPing){pings[seq]=current;control.write("Q "+std::to_string(seq)+"\n");nextPing=current+1000;while(pings.size()>10)pings.erase(pings.begin());}
        if(dma && !dmaSent && !getenv("OSD_TEST_KEYS") && control.online && shown>30){sendkey('P');dmaSent=true;}
if(getenv("OSD_TEST_KEYS") && control.online && shown>30){
 static int phase=0;
 if(phase<3 && shown>=unsigned(31+phase*120)){
 sendkey('P');printf("P_EVENT shown=%u phase=%d matched=%llu\n",unsigned(shown),++phase,(unsigned long long)overlay.matched);fflush(stdout);
 }
}
        control.pump(receive);
        unsigned frameSession;
        AVFrame *frame=nullptr;{std::lock_guard<std::mutex> guard(video.mutex);std::swap(frame,video.latest);frameSession=video.latestSession;}
        if(frame&&fresh){
            // A new host chooses a random initial sequence. Never compare across sessions.
            static unsigned overlaySession=0;
            if(overlaySession!=frameSession){
                overlaySession=frameSession;
                overlay.last=0;
                showTile=false;
                currentTile.fill(0);
                printf("OSD_SESSION_RESET session=%u\n",frameSession);
            }
            if(!texture||width!=frame->width||height!=frame->height){
                if(texture)SDL_DestroyTexture(texture);width=frame->width;height=frame->height;
                texture=SDL_CreateTexture(renderer,SDL_PIXELFORMAT_IYUV,SDL_TEXTUREACCESS_STREAMING,width,height);
                printf("STREAM_DISPLAY size=%dx%d output=%dx%d\n",width,height,outw,outh);fflush(stdout);
            }
            unsigned long long code=0;
            if(benchmark&&width>=384&&height>=12)for(int i=0;i<48;++i)code=(code<<1)|(frame->data[0][6*frame->linesize[0]+i*8+4]>128?1:0);
            const double before=now();
            showTile=overlay.get(frame->data[0],width,height,frame->linesize[0],currentTile);
            if(!(fastPresent&&presenter.present(frame))){
                SDL_UpdateYUVTexture(texture,nullptr,frame->data[0],frame->linesize[0],frame->data[1],frame->linesize[1],frame->data[2],frame->linesize[2]);
                SDL_RenderCopy(renderer,texture,nullptr,nullptr);
                if(showTile)osd::sdl(renderer,currentTile,outw,outh);
                if(showTile && overlay.source==osd::HwAck)osd::previewSDL(currentTile,renderer,outw,outh);
                SDL_RenderPresent(renderer);
            }
            if(getenv("OSD_TEST_KEYS") && !snapshotPath.empty()){
 static bool saved[3]={};int ix=shown>=520?2:shown>=235?1:0;
 if(!saved[ix]&&shown>=118&&showTile==(ix!=1)){
 auto file=snapshotPath+std::to_string(ix)+".bmp";
 auto im=SDL_CreateRGBSurfaceWithFormat(0,outw,outh,32,SDL_PIXELFORMAT_ARGB8888);
 if(im){if(!SDL_RenderReadPixels(renderer,nullptr,SDL_PIXELFORMAT_ARGB8888,im->pixels,im->pitch)&&!SDL_SaveBMP(im,file.c_str()))saved[ix]=true;SDL_FreeSurface(im);}
 }
}
if(!getenv("OSD_TEST_KEYS")&&!snapshotSaved&&!snapshotPath.empty()&&shown>=300){
                if(fastPresent)snapshotSaved=presenter.snapshot(snapshotPath);
                auto *image=fastPresent?nullptr:SDL_CreateRGBSurfaceWithFormat(0,outw,outh,32,SDL_PIXELFORMAT_ARGB8888);
                if(image){if(SDL_RenderReadPixels(renderer,nullptr,SDL_PIXELFORMAT_ARGB8888,image->pixels,image->pitch)==0&&SDL_SaveBMP(image,snapshotPath.c_str())==0){snapshotSaved=true;printf("STREAM_SNAPSHOT %s\n",snapshotPath.c_str());fflush(stdout);}SDL_FreeSurface(image);}
            }
            const double after=now();presents.push_back(after-before);++shown;++intervalFrames;
            if(!firstDisplayed){firstDisplayed=after;printf("STREAM_FIRST_FRAME startup_ms=%.2f\n",after-start);fflush(stdout);}
            if((code>>32)==0xa55a){++markers;unsigned id=code&65535;if(id!=lastProbe&&probes.count(id)){latencies.push_back(after-probes[id]);lastProbe=id;probes.erase(probes.begin(),probes.upper_bound(id));}}
        }else if(!fresh && current-lastWaiting>250){
            SDL_SetRenderDrawColor(renderer,7,15,25,255);SDL_RenderClear(renderer);
            SDL_Rect accent{outw/9,outh/3,4,170};SDL_SetRenderDrawColor(renderer,100,227,193,255);SDL_RenderFillRect(renderer,&accent);
            font.draw(renderer,"BOUNDARY / STREAM",outw/9+24,outh/3,18,{100,227,193,255});
            font.draw(renderer,hadStream?"连接中断，正在重新连接":"等待主机服务器",outw/9+24,outh/3+38,32,{235,245,255,255});
            font.draw(renderer,"请在 Windows 打开「边界竞技场服务器」并启动",outw/9+24,outh/3+99,18,{149,174,196,255});
            font.draw(renderer,"连接恢复后自动继续  ·  F12 返回桌面",outw/9+24,outh/3+135,16,{111,143,168,255});
            SDL_RenderPresent(renderer);lastWaiting=current;
        }
        const bool hadDecodedFrame=frame!=nullptr;
        av_frame_free(&frame);
        if(current-report>=2000){
            displayFps=intervalFrames*1000./(current-report);intervalFrames=0;report=current;
            control.write("T "+std::to_string(displayFps)+" "+std::to_string(rtt)+"\n");
            printf("STREAM_CLIENT_STATS fps=%.2f decoded=%u dropped=%u control_ms=%.2f decode_ms=%.2f present_p50_ms=%.2f video_sessions=%u\n",displayFps,video.decoded.load(),video.dropped.load(),rtt,video.decodeMs.load(),percentile(presents,.5),video.sessions.load());fflush(stdout);
            if(overlay.dir>=0){
                printf("OSD_LIVE last=%u matched=%llu late=%llu shown=%d\n",overlay.last,
                       (unsigned long long)overlay.matched,(unsigned long long)overlay.late,int(showTile));
                fflush(stdout);
            }
            if(!benchmark){presents.clear();rtts.clear();}
        }
        if(!hadDecodedFrame)SDL_Delay(fresh?1:5);
    }
    control.write("S "+std::to_string(++seq)+" 0 0 0 0\n");control.pump(receive);
    const double elapsed=(now()-start)/1000.;
    const double active=firstDisplayed?(now()-firstDisplayed)/1000.:0;
    stopping=true;decode.join();capture(false);
    printf("STREAM_RESULT seconds=%.3f frames=%u average_fps=%.3f markers=%u probes=%zu latency_p50_ms=%.2f latency_p95_ms=%.2f control_p50_ms=%.2f present_p50_ms=%.2f decoded=%u dropped=%u\n",elapsed,shown,shown/elapsed,markers,latencies.size(),percentile(latencies,.5),percentile(latencies,.95),percentile(rtts,.5),percentile(presents,.5),video.decoded.load(),video.dropped.load());fflush(stdout);
    printf("STREAM_ACTIVE_RESULT display_seconds=%.3f display_fps=%.3f startup_seconds=%.3f\n",active,active?shown/active:0,firstDisplayed?(firstDisplayed-start)/1000.:elapsed);fflush(stdout);
    printf("OSD_COUNTERS seen=%llu matched=%llu bad=%llu late=%llu missing=%llu expired=%llu\n",
       (unsigned long long)overlay.seen,(unsigned long long)overlay.matched,(unsigned long long)overlay.invalid,
       (unsigned long long)overlay.late,(unsigned long long)overlay.missing,(unsigned long long)overlay.expired);
    presenter.close();
    if(texture)SDL_DestroyTexture(texture);SDL_DestroyRenderer(renderer);SDL_DestroyWindow(window);SDL_EnableScreenSaver();SDL_Quit();
    return 0;
}





