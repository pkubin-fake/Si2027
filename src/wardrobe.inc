// Optional indexed studio skin, bound to the exact base rig ID. Keep the
// original first-person hands, sockets, weapon transforms and network IDs.
#include "wardrobe_ids.h"
namespace {
struct WardVertex {
    float pos[3];
    int8_t normal[3];
    uint8_t surface;
    float uv[2];
    uint8_t joints[4], weights[4], color[4];
};
static_assert(sizeof(WardVertex)==36);
void applyWardrobe(CharacterAsset &a, bool marine, std::vector<quint32> &indices){
    const auto fileName=marine?"/Deepseek.ward":"/Claude.ward";
    QFile f(QCoreApplication::applicationDirPath()+fileName);
    require(f.open(QIODevice::ReadOnly) && f.size()>=16 && f.size()<=160*1024*1024, "Wardrobe file missing or too large");
    const QByteArray data=f.readAll();
    require(QCryptographicHash::hash(data,QCryptographicHash::Sha256).toHex()==(marine?marineSha:amberSha), "Wardrobe content mismatch");
    const char *p=data.constData(),*end=p+data.size();
    auto read=[&](size_t bytes){require(bytes<=size_t(end-p),"Truncated mesh");auto a=p;p+=bytes;return a;};
    auto num=[&](){return qFromLittleEndian<qint32>(read(4));};
    require(!memcmp(read(4),"WD19",4) && num()==int(marine),"Bad wardrobe signature");
    const int groups=num(),images=num();
    require(groups>0 && groups<=64 && images==(marine?6:0),"Invalid material table");
    const int imgFirst=int(a.images.size());
    for(int i=0;i<images;i++){
        int len=num();require(len>0 && len<32000000,"Bad material size");
        const auto raw=read(len);
        auto image=QImage::fromData(reinterpret_cast<const unsigned char*>(raw),len,"PNG");
        require(!image.isNull() && image.width()<=4096 && image.height()<=4096,"Bad material image");
        a.images.emplace_back(image.convertToFormat(QImage::Format_RGBA8888));
    }
    // Capture the weapon-specific references first. After the remap we can
    // release the old body copies without touching their calibrated poses.
    std::map<QString,std::vector<CharacterPrimitive>> keep;
    std::map<int,int> spans;
    for(auto &[key,pose]:a.poses){
        if(!key.startsWith("fp_")&&!key.startsWith("world_")&&key!="entry_pistol")continue;
        const bool fp=key.startsWith("fp_");
        const auto &old=pose.primitives;
        if(marine && fp && !pose.rig.enabled){
            require(old.size()>1,"Missing arm anchors");
            const auto &skin=old.at(1);
            for(int side=0;side<2;++side){
                int i=15+3*side;
                auto wrist=side?pose.leftWrist:pose.rightWrist;
                QVector3D direction;
                for(int n=0;n<skin.count/2;++n){
                    auto &v=a.vertices[skin.first+side*skin.count/2+n];
                    auto r=QVector3D(v.position[0],v.position[1],v.position[2])-wrist;
                    if(r.length()>.175f&&r.length()<.255f)direction+=r;
                }
                if(direction.isNull())direction=QVector3D(side?-.3f:.3f,-.4f,1.f);
                pose.rig.bind[i+2]=wrist;
                pose.rig.bind[i+1]=wrist+.256f*direction.normalized();
                pose.rig.bind[i]=pose.rig.bind[i+1]+.275f*QVector3D(side?-.32f:.32f,-.52f,.82f).normalized();
            }
        }
        for(auto part:old){
            const int mat=part.material;
            const bool hand=(mat>=3&&mat<=6)||(mat>=9&&mat<=12)||(mat>=15&&mat<=18);
            if(marine?hand:(fp&&(mat==1||mat==2))){
                keep[key].push_back(part);
                spans[part.first]=std::max(spans[part.first],part.count);
            }
        }
    }
    std::map<int,int> remap;
    auto &verts=a.vertices;
    int base=0;
    for(auto [start,count]:spans){
        require(base<=start&&size_t(start+count)<=verts.size(),"Overlapping pose segments");
        remap[start]=base;
        memmove(verts.data()+base,verts.data()+start,size_t(count)*sizeof(CharacterVertex));
        base+=count;
    }
    verts.resize(base);
    for(auto &[key,parts]:keep)for(auto &part:parts)part.first=remap.at(part.first);
    std::vector<CharacterPrimitive> lobby,world,arm,distant;
    for(int k=0;k<groups;++k){
        const int flags=num(),tag=num(),nv=num(),ni=num();
        require(nv>0 && nv<=2000000 && ni>0 && ni%3==0 && ni<=9000000 && tag>=-1 && tag<(marine?10:6),"Invalid indexed surface");
        const auto start=int(verts.size());
        require(start+nv<=6000000,"Invalid vertex budget");
        const auto raw=read(size_t(nv)*sizeof(WardVertex));
        verts.resize(start+nv);
        for(int i=0;i<nv;++i){
            WardVertex x;memcpy(&x,raw+i*sizeof(x),sizeof(x));
            auto &v=verts[start+i]; v.lean=0;
            memcpy(v.position,x.pos,sizeof(x.pos));memcpy(v.uv,x.uv,sizeof(x.uv));
            memcpy(v.paint,x.color,3);v.paint[3]=x.surface;
            for(int n=0;n<3;++n)v.normal[n]=float(x.normal[n])/127.f;
            if(v.normal[0]==0&&v.normal[1]==0&&v.normal[2]==0)v.normal[1]=1;
            for(int n=0;n<4;++n){
                v.joints[n]=x.joints[n]; v.weights[n]=float(x.weights[n])/255.f;
                require(x.joints[n]<(marine?86:63),"Missing joint in palette");
            }
        }
        CharacterPrimitive part;
        part.first=int(indices.size());part.count=ni;part.indexed=true;
        CharacterMaterial material;
        if(tag>=0){
            if(marine){
                const int textureIds[10]={0,1,-1,-1,-1,-1,2,3,4,5};
                if(textureIds[tag]>=0)material.texture=imgFirst+textureIds[tag];
                else {
                    static const QVector4D hands[]={{.95,.77,.75,1},{.97,.75,.73,1},{.96,.83,.84,1},{.99,.94,.92,1}};
                    material.color=hands[tag-2];
                }
            }else material=a.materials.at(tag);
        }
        material.doubleSided=true;
        part.material=int(a.materials.size());
        a.materials.push_back(material);
        const auto ix=read(size_t(ni)*4);
        indices.resize(part.first+ni);
        for(int j=0;j<ni;j++){
            const auto local=qFromLittleEndian<quint32>(ix+4*j);
            require(local<quint32(nv),"Bad triangle index");
            indices[part.first+j]=start+local;
        }
        if(flags&1)lobby.push_back(part);
        if(flags&2)world.push_back(part);
        if(flags&4)arm.push_back(part);
        if(flags&8)distant.push_back(part);
    }
    require(p==end&&!lobby.empty()&&!world.empty()&&!distant.empty()&&arm.size()==(marine?2:3),"Missing wardrobe parts");
    require(a.poses.count("world_pistol")!=0,"Missing pistol rig");
    if(marine){
        CharacterPose relaxed; relaxed.rig=a.poses.at("world_pistol").rig;
        a.poses.emplace("lobby_relaxed",std::move(relaxed));
        a.completeFirstPersonArms=true;
    }
    require(a.poses.count("lobby_relaxed")!=0,"Missing standing pose");
    for(auto &[key,pose]:a.poses){
        bool fp=key.startsWith("fp_");
        if(key=="lobby_relaxed"){pose.primitives=lobby;continue;}
        require(fp||key.startsWith("world_")||key=="entry_pistol","Unknown wardrobe pose");
        pose.primitives=fp?arm:world;
        pose.tidal=marine;
        if(!marine && key=="fp_creed"){
            // The open support hand bends away from the forearm. Bring
            // the shortened first-person ruffle onto the wrist for this
            // pose only, with a small overlap under the base of the palm.
            for(int side=0;side<2;++side){
                auto &cuff=pose.sourcePalette.at(side?62:61);
                const auto center=cuff.map(QVector3D(side?-.302f:.302f,.997f,-.163f));
                const auto wrist=side?pose.leftWrist:pose.rightWrist;
                QMatrix4x4 align;
                align.translate(wrist-center+QVector3D(0,0,side?-.011f:0.f));
                cuff=align*cuff;
            }
        }
        if(!fp)pose.distant=distant;
        for(auto &part:keep[key]){
            pose.primitives.push_back(part);
            if(!fp)pose.distant.push_back(part);
        }
        require(!pose.primitives.empty(),"Lost first person hands");
    }
    verts.shrink_to_fit();
    qInfo()<<"WARDROBE_READY"<<(marine?"Deepseek":"Claude")<<"poses"<<a.poses.size()<<"vertices"<<verts.size()<<"indices"<<indices.size()<<"retained"<<base;
}
}
