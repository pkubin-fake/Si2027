// One confirmed event per collision, retained by the server across snapshots.
struct Pulse {
    fps::Impact e;
    double at, amount;
    QString name;
    bool show=true;
    fps::Vec3 feet{};
};
std::deque<Pulse> pulses;
double fxTime=0;
#include "incoming.inc"
fps::Id fxLast=0,fxTick=0,fxPlayer=0;
QImage vapor;
void updateHits(const fps::Snapshot &s,fps::Id own,double seconds){
    fxTime=seconds;
    if(!own||own!=fxPlayer||s.tick<fxTick||s.phase==fps::Phase::Ready||entering()){
        pulses.clear();fxLast=0;hurt={};
    }
    fxPlayer=own;fxTick=s.tick;
    while(!pulses.empty()&&seconds-pulses.front().at>1.55)pulses.pop_front();
    if(!own||entering())return;
    auto me=s.players.find(own);
    if(me==s.players.end())return;
    if(hurt.spawn!=me->second.spawnSerial){hurt={};hurt.spawn=me->second.spawnSerial;}
    for(auto &e:s.impacts){
        if(e.serial<=fxLast)continue;
        fxLast=e.serial;
        if(!e.dummy&&e.victim==own&&e.owner!=own)incomingHit(s,e);
        if(e.owner!=own||(!e.dummy&&e.victim==own))continue;
        QString name=displayName(m_characterIndex);
        if(!e.dummy){
            name=QStringLiteral("对手");
            auto it=s.players.find(e.victim);
            if(it!=s.players.end()){
                auto *entry=appearance(QString::fromStdString(it->second.appearance));
                for(size_t i=0;i<roster.size();++i)
                    if(entry&&entry==roster[i].get())name=displayName(int(i));
            }
        }
        Pulse next{e,seconds,e.damage,name};
        for(auto i=pulses.rbegin();i!=pulses.rend()&&seconds-i->at<.41;++i){
            if(i->e.victim==e.victim&&i->e.dummy==e.dummy&&!i->e.kill&&i->show){
                next.amount+=i->amount;i->show=false;break;
            }
        }
        next.feet=e.point-fps::Vec3{0,1.2,0};
        if(e.dummy){for(auto &t:s.targets)if(t.id==e.victim)next.feet=t.position;}
        else if(s.players.count(e.victim))next.feet=s.players.at(e.victim).position;
        pulses.push_back(next);
    }
}
const Pulse *lastPulse(fps::Id id,bool dummy){
    for(auto i=pulses.rbegin();i!=pulses.rend();++i)
        if(i->e.victim==id&&i->e.dummy==dummy)return &*i;
    return nullptr;
}
void makeVapor(){
    vapor=QImage(128,128,QImage::Format_ARGB32_Premultiplied);
    auto hash=[](int i,int j){unsigned k=unsigned(i)*198491317u+unsigned(j)*6542989u;k^=k>>16;k*=0x7feb352du;k^=k>>15;return (k&65535)/65535.;};
    auto noise=[&](double x,double y){
        int i=int(floor(x)),j=int(floor(y));x-=i;y-=j;x*=x*(3-2*x);y*=y*(3-2*y);
        return (1-y)*((1-x)*hash(i,j)+x*hash(i+1,j))+y*((1-x)*hash(i,j+1)+x*hash(i+1,j+1));
    };
    for(int y=0;y<128;y++)for(int x=0;x<128;x++){
        double u=(x-63.5)/64,v=(y-63.5)/64,r=sqrt(u*u+v*v);
        double f=0;
        for(int k=0;k<5;k++){double n=4<<k;f+=noise(11+u*n,13+v*n)*(.51/(1<<k));}
        double a=std::clamp((1-r)*1.3+(f-.55)*1.64,0.,1.)*std::clamp((1-r)*5,0.,1.);
        vapor.setPixel(x,y,qPremultiply(qRgba(int(5+97*f*f),int(83+167*f),int(34+63*f),int(244*a))));
    }
}
void paintHits(QPainter &p){
    if(pulses.empty()||!m_worldVpValid||entering())return;
    p.save();p.setRenderHint(QPainter::Antialiasing);p.setRenderHint(QPainter::SmoothPixmapTransform);
    QPointF center(width()*.5,height()*.5);
    double scale=height()/720.;
    auto text=[&](QString value,int size,QColor col,QPointF c){
        QFont f(QStringLiteral("Sans Serif"));f.setPixelSize(size);f.setWeight(QFont::Black);
        QPainterPath path;path.addText(0,0,f,value);path.translate(c-path.boundingRect().center());
        p.setPen(QPen(QColor(11,22,26,220),3.4,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);p.drawPath(path);p.fillPath(path,col);
    };
    const Pulse *kill=nullptr;
    for(auto &hit:pulses){
        auto &e=hit.e;double t=fxTime-hit.at;
        if(e.kill){kill=&hit;vanishingSmoke(p,hit,t);}
        if(t>.67)continue;
        bool ok;auto c=projectDmaPoint(e.point,ok);if(!ok)continue;
        auto clip=m_worldVp*QVector4D(qv(e.point),1);
        double px=std::clamp(height()*.5*m_worldVp.row(1).toVector3D().length()/double(clip.w()),38.*scale,330.*scale);
        bool head=e.part==fps::HitPart::Head;
        if(vapor.isNull())makeVapor();
        double u=t/.67,burst=1-exp(-t*11),fade=pow(1-u,1.7),strength=(e.kill?1.10:1.);
        p.save();p.translate(c);p.scale(px*strength,px*strength);
        for(int k=0;k<10;k++){
            double a=k*2.39996+e.serial*1.7;
            double len=(.095+.049*(k%5))*burst;
            double rad=.075+(.10+.021*(k%4))*burst+.08*u;
            p.save();p.translate(cos(a)*len+u*u*.12,sin(a)*len*.79-u*(.36+.05*(k%6)));
            p.rotate(k*137+(k%2?-1:1)*u*84);p.setOpacity((k<4?.63:.43)*fade);
            p.drawImage(QRectF(-rad,-rad,2*rad,2*rad),vapor);p.restore();
        }
        for(int k=0;k<22&&t<.34;k++){
            double a=k*2.4+e.serial,dist=(.19+.06*(k%6))*burst;
            QPointF ray(cos(a),sin(a)*.82);
            auto tip=ray*dist+QPointF(0,t*t*1.19);
            p.setOpacity(1-t/.34);
            p.setPen(QPen(k%3?QColor("#28f078"):QColor("#ceff98"),.009+.004*(k%3),Qt::SolidLine,Qt::RoundCap));
            p.drawLine(tip,tip-ray*(.012+.029*(k%4==0)));
        }
        p.restore();
        if(hit.show&&t<.60){
            p.save();p.translate(c+QPointF((c.x()>width()*.8?-1:1)*(42*scale+.21*px),-scale*(29+76*t)));
            double pop=scale*(1+.23*exp(-t*14));p.scale(pop,pop);
            p.setOpacity(std::clamp((.6-t)/.22,0.,1.));
            text(QString::number(hit.amount,'f',std::abs(hit.amount-std::round(hit.amount))<1e-6?0:1),head?34:29,e.kill?QColor("#ff5851"):head?QColor("#ffdb58"):Qt::white,{});
            p.restore();
        }
    }
    auto &h=pulses.back();bool head=h.e.part==fps::HitPart::Head;
    double t=fxTime-h.at,d=h.e.kill?(head?.30:.25):(head?.16:.12);
    if(t<d){
        p.save();p.translate(center);p.scale(scale,scale);double u=t/d;
        p.setOpacity(std::min(1.,(1-u)*2.6));
        double gap=7+7*pow(std::max(0.,1-4*u),2)+u*u*(h.e.kill?12:5);
        for(int i=0;i<4;++i){
            p.rotate(90);QPointF a(gap,gap),b=a+QPointF(h.e.kill?10:7,h.e.kill?10:7);
            p.setPen(QPen(QColor(15,24,22,183),5));p.drawLine(a,b);
            p.setPen(QPen(h.e.kill?QColor("#ff4546"):head?QColor("#ffd346"):Qt::white,3));p.drawLine(a,b);
            if(head&&h.e.kill){p.setPen(QPen(QColor("#ffe376"),3));p.drawLine(a,a+QPointF(5,5));}
        }
        p.restore();
    }
    if(kill&&(t=fxTime-kill->at)<1.5){
        bool critical=kill->e.part==fps::HitPart::Head;
        QColor accent(critical?"#ffda70":"#72ffd1");
        p.save();p.translate(center+QPointF(0,scale*(234+16*exp(-t*19))));p.scale(scale,scale);
        p.setOpacity(std::clamp((1.5-t)/.3,0.,1.));
        QLinearGradient bg(-156,0,156,0);bg.setColorAt(0,Qt::transparent);bg.setColorAt(.24,QColor(5,21,30,225));bg.setColorAt(.76,QColor(5,21,30,225));bg.setColorAt(1,Qt::transparent);
        p.fillRect(QRectF(-156,-22,312,48),bg);
        p.setPen(QPen(accent,1.6));p.setBrush(QColor(10,28,38,222));
        for(int side:{-1,1})p.drawLine(QPointF(19*side,-22),QPointF(99*side,-22));
        p.save();p.translate(0,-22);p.rotate(45);p.drawRect(QRectF(-11,-11,22,22));p.fillRect(QRectF(-5,-5,10,10),accent);p.restore();
        text((critical?QStringLiteral("爆头击杀  "):QStringLiteral("击杀  "))+kill->name,19,Qt::white,{0,5});
        text(QStringLiteral("+100"),17,accent,{0,39});p.restore();
    }
    p.restore();
}

