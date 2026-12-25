// First person impulses are render-only: never feed them into aim or simulation.
struct HurtState {
    fps::Id spawn=0;
    double at=-100.,death=-100.,weight=0.,side=0.;
    fps::Vec3 incoming{};
    QString killer;
} hurt;
void incomingHit(const fps::Snapshot &s,const fps::Impact &e){
    hurt.at=fxTime;
    hurt.weight=std::clamp(.25+e.damage/32.,.28,1.);
    hurt.incoming=e.ray*(-1.);
    hurt.side=std::clamp(fps::dot(hurt.incoming,fps::rightDirection(m_yaw)),-1.,1.);
    if(e.kill){
        hurt.death=fxTime;
        auto it=s.players.find(e.owner);
        hurt.killer=QStringLiteral("玩家 %1").arg(e.owner);
        if(it!=s.players.end()){
            auto *entry=appearance(QString::fromStdString(it->second.appearance));
            for(size_t i=0;i<roster.size();++i)
                if(entry&&entry==roster[i].get())hurt.killer=displayName(int(i));
        }
    }
}
float hitImpulse()const{
    double t=fxTime-hurt.at;
    if(t<0||t>.25)return 0;
    return float(hurt.weight*std::sin(t*25.13274)*std::exp(-12*t)*1.6);
}
void hurtCamera(QMatrix4x4 &view,const fps::Player *local){
    if(!local||entering())return;
    float pulse=hitImpulse();
    QMatrix4x4 kick;
    kick.rotate(.66f*pulse,1,0,0);kick.rotate(-.46f*hurt.side*pulse,0,0,1);
    if(local->hp<=0&&hurt.death>=0){
        double u=std::clamp((fxTime-hurt.death)/.64,0.,1.);
        u=u*u*(3.-2.*u);
        kick.rotate(-6*u,1,0,0);kick.rotate(9*u*(hurt.side>=0?1:-1),0,0,1);
        view.translate(0,float(1.17*u),0);
    }
    view=kick*view;
}
void hurtWeapon(QMatrix4x4 &vp){
    float k=hitImpulse();
    if(!k||entering())return;
    QMatrix4x4 m;
    m.translate(float(-.014*k*hurt.side),-.016f*k,.028f*k);
    m.rotate(-2.35f*k,1,0,0);m.rotate(float(-3*k*hurt.side),0,0,1);
    vp*=m;
}
void hurtHud(QPainter &p,const fps::Player *local){
    if(!local||entering())return;
    const double t=fxTime-hurt.at;
    double flash=std::clamp(1.-t/.44,0.,1.);
    double low=local->hp>0&&local->hp<30?.19+.115*(.5+.5*std::sin(fxTime*5.4)):0.;
    double death=local->hp<=0?.38:0.;
    double red=std::min(.9,low+death+flash*flash*(.38+.45*hurt.weight));
    if(red<=0&&t>.78)return;
    p.save();p.setRenderHint(QPainter::Antialiasing);
    p.translate(width()*.5,height()*.5);
    if(red>0){
        p.save();p.scale(width()*.5,height()*.5);
        QRadialGradient shade(0,0,1.36);
        shade.setColorAt(0,Qt::transparent);shade.setColorAt(.42,Qt::transparent);
        shade.setColorAt(.72,QColor(226,9,22,int(red*147)));
        shade.setColorAt(.88,QColor(192,0,10,int(red*235)));
        shade.setColorAt(1,QColor(128,0,10,int(red*255)));
        p.fillRect(QRectF(-1,-1,2,2),shade);p.restore();
    }
    if(t>=0&&t<.78&&hurt.incoming.length()>.001){
        double x=fps::dot(hurt.incoming,fps::rightDirection(m_yaw));
        double z=fps::dot(hurt.incoming,fps::direction(m_yaw,0));
        p.rotate(std::atan2(x,z)*180/fps::Pi);
        double scale=height()/720.;
        p.scale(scale,scale);
        p.setOpacity(std::min(1.,(.78-t)*2.45));
        p.translate(0,-102-12*flash);
        QPainterPath arc;arc.moveTo(-72,17);arc.quadTo(0,-30,72,17);arc.quadTo(0,-7,-72,17);
        p.setPen(QPen(QColor(90,0,8,155),1.4));p.setBrush(QColor(255,36,35,246));p.drawPath(arc);
        p.setPen(Qt::NoPen);p.setBrush(QColor(255,87,56));
        p.drawPolygon(QPolygonF{{-8,-13},{0,-22},{8,-13}});
    }
    p.restore();
}
void vanishingSmoke(QPainter &p,const Pulse &hit,double t){
    if(t<0||t>1.44)return;
    auto foot=hit.feet;
    bool ok;auto c=projectDmaPoint(foot+fps::Vec3{0,.95,0},ok);
    if(!ok)return;
    auto clip=m_worldVp*QVector4D(qv(foot+fps::Vec3{0,.95,0}),1);
    double px=std::clamp(height()*.5*m_worldVp.row(1).toVector3D().length()/double(clip.w()),10.,height()*.66);
    if(vapor.isNull())makeVapor();
    double burst=1-std::exp(-t*9),u=t/1.44;
    p.save();p.translate(c);p.scale(px,px);
    for(int k=0;k<46;k++){
        double a=k*2.399963+hit.e.serial*.78;
        double h=(k%13)/12.-.5;
        double speed=.25+.07*(k%7);
        double x=std::cos(a)*(.11+.065*(k%4)+speed*burst*.78)+.28*u*u;
        double y=h*1.54+std::sin(a)*.23*burst-u*(.60+speed);
        double r=.29+.038*(k%4)+burst*(.14+speed*.21)+u*.08;
        double opacity=std::clamp((1.-u)*(1.-u)*1.45,0.,1.);
        p.save();p.translate(x,y);p.rotate(k*137.+(k%2?-85:75)*u);
        p.setOpacity(opacity*(k%3?.84:.63));
        p.drawImage(QRectF(-r,-r,2*r,2*r),vapor);p.restore();
    }
    p.restore();
}
