#include <grp.h>
#include "osd_frame.h"
#include <sys/file.h>
#include <sys/wait.h>
#include "dma_overlay_protocol.h"

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <linux/ioctl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

namespace {
#ifndef OSD_SIM_ONLY
constexpr std::size_t DmaBufferBytes = 4096;
constexpr std::size_t BarBytes = 4096;
constexpr std::uint32_t DmaIdleMask = 0xc0000000u;
constexpr std::uint32_t DmaIdleValue = 0xc0000000u;

#define GOWIN_SWITCH_BAR_OR_MEM _IOW('G', 0x5, unsigned long)
#define GOWIN_REQUEST_DMA_MEM _IOWR('G', 0x6, unsigned long)
#define GOWIN_RELEASE_DMA_MEM _IOW('G', 0x7, unsigned long)

struct GowinIoctlParam {
    union {
        std::uint32_t argv[8];
        struct {
            std::int32_t dmaIdx;
            std::uint32_t dmaSize;
            std::uint32_t dmaRealloc;
            std::uint32_t reserved;
            void *dmaAddr;
            std::uint64_t dmaHandle;
        };
        struct {
            std::int32_t index;
            std::uint32_t dmaSelect;
        };
    };
};

struct GowinBar {
    volatile std::uint32_t ctrl;
    volatile std::uint32_t chsw;
    volatile std::uint32_t intr;
    volatile std::uint32_t aclr;
    volatile std::uint32_t ista;
    volatile std::uint32_t reserved1[3];
    volatile std::uint32_t devctrl;
    volatile std::uint32_t reserved2[55];
    struct Channel {
        volatile std::uint32_t rdmaSrcLo;
        volatile std::uint32_t rdmaSrcHi;
        volatile std::uint32_t rdmaLen;
        volatile std::uint32_t rdmaTag;
        volatile std::uint32_t rdmaInterruptLevel;
        volatile std::uint32_t rdmaStatus;
        volatile std::uint32_t rdmaReserved[58];
        volatile std::uint32_t wdmaDstLo;
        volatile std::uint32_t wdmaDstHi;
        volatile std::uint32_t wdmaLen;
        volatile std::uint32_t wdmaTag;
        volatile std::uint32_t wdmaInterruptLevel;
        volatile std::uint32_t wdmaStatus;
        volatile std::uint32_t wdmaReserved[58];
    } channel[8];
};

#endif
volatile std::sig_atomic_t running = 1;

void stopSignal(int) {
    running = 0;
}

#ifndef OSD_SIM_ONLY
bool dmaIdle(std::uint32_t status) {
    return status != 0xffffffffu && (status & DmaIdleMask) == DmaIdleValue;
}

bool waitIdle(volatile std::uint32_t *status, unsigned timeoutUs, std::uint32_t &last) {
    const auto end=osd::ns()+1000ull*timeoutUs;
    do {
        __sync_synchronize();
        last = *status;
        if (dmaIdle(last))
            return true;
        if (last == 0xffffffffu)
            return false;
        usleep(1);
    } while(osd::ns()<end);
    return false;
}

bool switchMapping(int fd, bool bar, int index) {
    GowinIoctlParam parameter{};
    // Driver UAPI uses 0 for BAR and 1 for coherent DMA memory.
    parameter.dmaSelect = bar ? 0u : 1u;
    parameter.index = index;
    return ioctl(fd, GOWIN_SWITCH_BAR_OR_MEM, &parameter) == 0;
}

std::uint64_t requestBuffer(int fd, int index) {
    GowinIoctlParam parameter{};
    parameter.dmaIdx = index;
    parameter.dmaSize = DmaBufferBytes;
    parameter.dmaRealloc = 0;
    if (ioctl(fd, GOWIN_REQUEST_DMA_MEM, &parameter) != 0)
        return 0;
    return parameter.dmaHandle;
}

bool releaseBuffer(int fd, int index) {
    GowinIoctlParam parameter{};
    parameter.dmaIdx = index;
    return ioctl(fd, GOWIN_RELEASE_DMA_MEM, &parameter) == 0;
}

void *mapSelected(int fd, bool bar, int index, std::size_t bytes) {
    if (!switchMapping(fd, bar, index))
        return MAP_FAILED;
    return mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
}

#endif
#ifndef OSD_SIM_ONLY
struct Bus {
 int device=-1;
 GowinBar *bar=nullptr;
 uint64_t srcDma=0,dstDma=0;
 volatile uint32_t *src=nullptr,*dst=nullptr;
 bool uncertain=false;
 bool idle()const{
  return bar&&dmaIdle(bar->channel[0].rdmaStatus)&&dmaIdle(bar->channel[0].wdmaStatus);
 }
 bool begin(){
  device=open("/dev/gowin_pcie_demo",O_RDWR|O_CLOEXEC|O_SYNC);
  if(device<0||flock(device,LOCK_EX|LOCK_NB))return false;
  auto b=mapSelected(device,true,0,BarBytes);
  if(b==MAP_FAILED)return false;
  bar=static_cast<GowinBar*>(b);
  if(!idle())return false;
  if(!(srcDma=requestBuffer(device,0))||!(dstDma=requestBuffer(device,1)))return false;
  auto a=mapSelected(device,false,0,DmaBufferBytes);
  if(a==MAP_FAILED)return false;
  src=static_cast<volatile uint32_t*>(a);
  auto z=mapSelected(device,false,1,DmaBufferBytes);
  if(z==MAP_FAILED)return false;
  dst=static_cast<volatile uint32_t*>(z);
  return idle();
 }
 bool transfer(const DmaOverlayFrame &q,osd::Bytes &b){
  if(!idle() || uncertain || !osd::requestOK(q))return false;
  auto &c=bar->channel[0];
  uint32_t words[1024];
  std::memcpy(words,&q,sizeof q);
  for(int i=0;i<1024;i++){src[i]=words[i];dst[i]=0xccccccccu;}
  __sync_synchronize();
  bar->ctrl=1;
  bar->chsw=0x00010001u;
  __sync_synchronize();
  // V78 reserved command register. Four wire encodings, only one decodes.
  constexpr uint32_t arm=0x54524143;
  for(uint32_t v:{arm,__builtin_bswap32(arm),~arm,__builtin_bswap32(~arm)}){
   bar->reserved2[0]=v;(void)bar->reserved2[0];__sync_synchronize();
  }
  c.rdmaSrcLo=uint32_t(srcDma);c.rdmaSrcHi=uint32_t(srcDma>>32);c.rdmaLen=1024;
  __sync_synchronize();
  uncertain=true;
  c.rdmaTag=0x31;(void)c.rdmaTag;
  uint32_t status=0;
  if(!waitIdle(&c.rdmaStatus,1000000,status))return false;
  // Reserve a worst-case 8192 * 64 cycles per actor at 100 MHz.
  // No team, position, visibility or health selection on the CPU.
  uint64_t budget=500000;
  auto deadline=osd::ns()+budget;
  do{usleep(100);}while(osd::ns()<deadline);
  if(!idle())return false;
  c.wdmaDstLo=uint32_t(dstDma);c.wdmaDstHi=uint32_t(dstDma>>32);c.wdmaLen=1024;
  __sync_synchronize();
  c.wdmaTag=0x41;(void)c.wdmaTag;
  if(!waitIdle(&c.wdmaStatus,1000000,status))return false;
  deadline=osd::ns()+50000000;
  do{
   __sync_synchronize();
   for(int i=0;i<1024;i++)words[i]=dst[i];
   bool invert=words[0]==~0x34474445u;
   if(invert)for(auto &w:words)w=~w;
   std::memcpy(b.data(),words,sizeof words);
   if(osd::verify(b,q.sequence,&q)>=0 && idle()){
    uncertain=false;
    std::printf("C2H seq=%u inverted_wire=%d crc=%08x\n",q.sequence,invert,osd::read32(b.data()+4092));
    return true;
   }
   usleep(100);
  }while(osd::ns()<deadline);
  return false;
 }
 ~Bus(){
  if(uncertain||(srcDma&&!idle())){
   std::fprintf(stderr,"DMA_UNCERTAIN: retain allocations; do not retry or unload.\n");
   return;
  }
  if(src)munmap(const_cast<uint32_t*>(src),DmaBufferBytes);
  if(dst)munmap(const_cast<uint32_t*>(dst),DmaBufferBytes);
  if(bar)munmap(bar,BarBytes);
  if(dstDma)releaseBuffer(device,1);
  if(srcDma)releaseBuffer(device,0);
  if(device>=0)close(device);
 }
};
#else
// SIM only. Replay validated fixtures or use the cycle-accurate Icarus DUT.
static bool live=false;
struct Bus {
 FILE *to=nullptr,*from=nullptr;
 pid_t pid=-1;
 bool begin(){
  if(!live)return true;
  int command[2],response[2];
  if(pipe2(command,O_CLOEXEC)||pipe2(response,O_CLOEXEC))return false;
  pid=fork();
  if(pid<0)return false;
  if(pid==0){
   if(dup2(command[0],0)<0||dup2(response[1],1)<0)_exit(125);
   execlp("vvp","vvp","bridge.vvp",nullptr);_exit(126);
  }
  close(command[0]);close(response[1]);
  to=fdopen(command[1],"w");from=fdopen(response[0],"r");
  return to&&from;
 }
 bool transfer(const DmaOverlayFrame &q,osd::Bytes &b){
  if(!live){
   auto path="evidence/"+std::to_string(q.sequence)+".rtl";
   int fd=open(path.c_str(),O_RDONLY|O_CLOEXEC|O_NOFOLLOW);
   if(fd<0)return false;
   bool ok=osd::exact(fd,b.data(),b.size());close(fd);return ok;
  }
  std::fprintf(to,"0\n");
  for(int i=0;i<4096;i+=4)std::fprintf(to,"%08x\n",osd::read32(reinterpret_cast<const uint8_t*>(&q)+i));
  if(std::fflush(to))return false;
  char row[160];int cycles=0,ready=0;
  if(!std::fgets(row,sizeof row,from)||std::sscanf(row,"STATE %d %d",&cycles,&ready)!=2||!ready)return false;
  for(int i=0;i<128;i++){
   if(!std::fgets(row,sizeof row,from)||std::strlen(row)!=65)return false;
   for(int k=0;k<32;k++){
    unsigned v=0;
    if(std::sscanf(row+2*k,"%2x",&v)!=1)return false;
    b[i*32+31-k]=uint8_t(v);
   }
  }
  return true;
 }
 ~Bus(){
  if(to)std::fclose(to);
  if(from)std::fclose(from);
  if(pid>0)waitpid(pid,nullptr,0);
 }
};
#endif
} // namespace

int main(int argc,char **argv){
#ifdef OSD_SIM_ONLY
 constexpr auto mode="sim";constexpr auto source=osd::SimAck;
 if(argc!=2)return 2;
 live=!std::strcmp(argv[1],"--sim-rtl");
 if(!live&&std::strcmp(argv[1],"--sim-replay"))return 2;
#else
 constexpr auto mode="hw";constexpr auto source=osd::HwAck;
 if(argc!=2||std::strcmp(argv[1],"--verified-lab-sram"))return 2;
#endif
 std::signal(SIGINT,stopSignal);std::signal(SIGTERM,stopSignal);std::signal(SIGPIPE,SIG_IGN);
 Bus bus;
 if(!bus.begin())return 4;
 if(geteuid()==0){
  if(setgroups(0,nullptr)||setgid(1200)||setuid(1200)||geteuid()!=1200)return 7;
 }
 umask(0077);
 std::string path=std::string(mode)+"/osd16.sock";
 if(mkdir(mode,0700)&&errno!=EEXIST)return 3;
 int dir=osd::privateDir(mode);
 if(dir<0||flock(dir,LOCK_EX|LOCK_NB))return 3;
 int server=socket(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0);
 sockaddr_un addr{};addr.sun_family=AF_UNIX;
 std::memcpy(addr.sun_path,path.c_str(),path.size()+1);
 if(server<0||bind(server,reinterpret_cast<sockaddr*>(&addr),sizeof(addr)))return 3;
 if(chmod(path.c_str(),0600)||listen(server,1) ){
  std::perror("OSD_INIT_REFUSED");unlink(path.c_str());return 4;
 }
 std::printf("OSD_READY %s\n",mode);std::fflush(stdout);
 bool healthy=true;
 while(running && healthy){
  pollfd p{server,POLLIN,0};
  int n=poll(&p,1,200);
  if(n<0&&errno!=EINTR){healthy=false;break;}
  if(n<=0)continue;
  int c=accept4(server,nullptr,nullptr,SOCK_CLOEXEC);
  if(c<0)continue;
  timeval tv{1,0};
  setsockopt(c,SOL_SOCKET,SO_RCVTIMEO,&tv,sizeof tv);
  setsockopt(c,SOL_SOCKET,SO_SNDTIMEO,&tv,sizeof tv);
  uint32_t last=0;
  while(running){
   DmaOverlayFrame q{},ack{};
   if(!osd::exact(c,&q,sizeof q))break;
   if(!osd::requestOK(q)||(last&&!osd::newer(q.sequence,last)))break;
   last=q.sequence;
   osd::Bytes b{};
   auto start=osd::ns();
   if(!bus.transfer(q,b)){fprintf(stderr,"DMA failure: inspection required\n");while(true)pause();}
   int tiles=osd::verify(b,q.sequence,&q);
   if(tiles<0||!osd::publish(dir,source,q,b)){healthy=false;break;}
   ack.sequence=q.sequence;ack.enemyCount=unsigned(tiles);ack.status=source;
   dmaOverlaySeal(ack);
   std::printf("OSD_RESULT %s seq=%u rows=%d dt_us=%llu\n",mode,q.sequence,tiles,
      static_cast<unsigned long long>((osd::ns()-start)/1000));
   std::fflush(stdout);
   if(!osd::exact(c,&ack,sizeof ack,true))break;
  }
  close(c);
 }
 close(server);unlink(path.c_str());close(dir);
 return healthy?0:5;
}

