// Render and select with the same slot mapping, including both settings panels.
    bool m_blade=false;
    fps::Id m_inventorySpawn=0;
    int m_claimed=0;
    QString slotLabel(int slot) const {
        if(slot==3)return QStringLiteral("刀");
        if(slot==4)return QStringLiteral("手枪");
        auto p=m_session.local();
        if(!p || slot<1 || slot>2)return QStringLiteral("空");
        auto kind=p->primary[slot-1];
        return kind==fps::WeaponKind::Count?QStringLiteral("空"):QString::fromUtf8(fps::weaponSpec(kind).name);
    }
    int activeSlot() const {
        if(m_blade)return 3;
        if(m_selectedWeapon==fps::WeaponKind::Pistol)return 4;
        auto p=m_session.local();
        return p && p->primary[0]==m_selectedWeapon?1:2;
    }
    void equip(int slot){
        if(slot<1 || slot>4)return;
        auto p=m_session.local();
        if(slot<=2){
            if(!p || p->primary[slot-1]==fps::WeaponKind::Count)return;
            m_selectedWeapon=p->primary[slot-1];
        }else if(slot==4)m_selectedWeapon=fps::WeaponKind::Pistol;
        m_blade=slot==3;
        resetPrimary();m_aimToggled=false;m_aim.reset();m_dualActive=false;
        m_viewMuzzleValid=false;
    }
    void syncLoadout(){
        auto p=m_session.local();
        if(!p || !m_session.map().supply)return;
        int count=int(p->primary[0]!=fps::WeaponKind::Count)+int(p->primary[1]!=fps::WeaponKind::Count);
        if(m_inventorySpawn!=p->spawnSerial || !p->owns(m_selectedWeapon) || count<m_claimed){
            m_inventorySpawn=p->spawnSerial;
            m_selectedWeapon=p->weapon;
            equip(p->melee?3:activeSlotForGun(*p));
        }else if(count>m_claimed)equip(count);
        m_claimed=count;
    }
    int activeSlotForGun(const fps::Player &p) const {
        return p.weapon==fps::WeaponKind::Pistol?4:p.primary[0]==p.weapon?1:2;
    }
    void tableHud(QPainter &painter,const fps::Player &p){
        const auto &map=m_session.map();
        if(!map.supply || p.hp<=0)return;
        painter.save();
        painter.setFont(QFont("Sans Serif",10,QFont::Bold));
        int w=std::min(111,width()/5);
        for(int i=1;i<=4;++i){
            QRect chip(18+(w+5)*(i-1),103,w,25);
            const bool active=i==activeSlot();
            painter.fillRect(chip,active?QColor("#83e5d6"):QColor("#243745"));
            painter.setPen(active?QColor("#11232c"):QColor("#e0edf0"));
            painter.drawText(chip,Qt::AlignCenter,QString("%1   %2").arg(i).arg(slotLabel(i)));
        }
        painter.setFont(QFont("Sans Serif",9));
        painter.setPen(QColor("#b5c9d0"));
        painter.drawText(19,148,QStringLiteral("F 拾取 / 开门    1–4 切换    左键%1    Alt 释放鼠标    Esc 设置")
                         .arg(m_blade?QStringLiteral("挥刀"):QStringLiteral("射击")));
        const auto focus=fps::tableFocus(map,p.position,m_yaw,m_pitch);
        if(m_blade && focus.pick<0){painter.restore();return;}
        for(size_t j=map.walls.size()-map.spawns.size();j<map.walls.size();++j){
            const auto &box=map.walls[j];
            if((p.position-box.center).length()>4.8)continue;
            for(int i=0;i<3;++i){
                bool ok=false;
                QPointF point=projectDmaPoint(fps::tablePoint(box,i)+fps::Vec3{0,.25,0},ok);
                if(!ok || point.y()>height()-86 || point.y()<100)continue;
                const auto k=fps::TableOrder[i];
                bool focusHere=focus.table==int(j)&&focus.pick==i;
                QRectF tag(point.x()-38,point.y()-12,76,24);
                painter.fillRect(tag,focusHere?QColor("#85ebd4"):QColor(13,29,39,220));
                painter.setPen(focusHere?QColor("#0b222a"):QColor("#e8f3f3"));
                painter.drawText(tag,Qt::AlignCenter,QString::fromUtf8(fps::weaponSpec(k).name)+(p.owns(k)?" ✓":""));
            }
        }
        if(focus.pick>=0){
            auto k=fps::TableOrder[focus.pick];
            const QString name=QString::fromUtf8(fps::weaponSpec(k).name);
            const QString prompt=p.owns(k)?QStringLiteral("已装备 · %1").arg(name):m_claimed==2?
                QStringLiteral("主武器栏已满 · %1").arg(name):QStringLiteral("[ F ]  拾取 %1  →  %2 号位").arg(name).arg(m_claimed+1);
            QRect line(width()/2-132,height()-112,264,31);
            painter.fillRect(line,QColor(8,23,31,222));
            painter.setPen(QColor("#8ff2d6"));
            painter.drawText(line,Qt::AlignCenter,prompt);
        }
        painter.restore();
    }
    fps::visual::MeleeGesture gestureFor(const fps::Player &p) const {
        return fps::visual::creedGesture(p.meleeStage,p.meleeTime,p.melee &&
            (p.meleeAttacking || (p.meleeStage==1 && p.meleeSerial && p.meleeTime>=fps::meleeDuration(1))),
            p.meleeEntryLift);
    }
    void drawKnife(const fps::Player &p,const QMatrix4x4 &projection){
        using namespace fps::visual;
        auto motion=foreground::action(p.meleeStage,p.meleeTime,p.melee &&
            (p.meleeAttacking || (p.meleeStage==1 && p.meleeSerial && p.meleeTime>=fps::meleeDuration(1))),
            float(p.meleeEntryLift));
        // Move only the forearm pole, leaving the held object and wrist
        // exactly on the authored stop while fabric settles.
        if(p.melee && p.meleeAttacking && p.meleeStage==2)
            motion.sleeve+=foreground::sleeveAccent(p.meleeTime);
        const auto frame=viewmodelLocomotion(m_worldLocomotion[p.id].state());
        if(!activeModel().ready() || !activeModel().asset().poses.count("fp_creed")){
            auto pose=frame;
            pose.translate(motion.origin);
            pose.rotate(motion.orientation);
            pose.scale(.6f*.63f);
            draw("equipped",pose,{1,1,1});
            draw("fallback_glove",pose,{1,1,1});
            return;
        }
        const auto &b=activeModel().pose("fp_creed");
        // The dragon pack has a long drape on its upper arm. Allow room
        // for it beyond the right edge; the whole arm retains its bind lengths.
        if(activeModel().asset().name.startsWith(QStringLiteral("紫发龙翼"))){
            const float out=meleeEase((motion.origin.x()-.279f)/.18f);
            motion.origin.setX(motion.origin.x()+.52f*out);
        }
        // Reference pose in camera space, fitted to the supplied 16:9 frame.
        // The same solved hand palette drives the sleeve, hand and prop.
        const auto &rig=b.rig;
        const auto &j=rig.bind;
        const auto grip=motion.orientation;
        const float fit=.63f;
        const QVector3D socket(-.006f,.015f,-.012f);
        const auto leftRot=QQuaternion(.542f,.352f,.114f,-.756f).normalized();
        auto animated=locomotionPalette(rig,{},b.gunOrigin);
        for(int side=0;side<2;++side){
            const int h=15+side*3,e=h+1,w=h+2;
            const float upper=(j[e]-j[h]).length(),lower=(j[w]-j[e]).length();
            const float pull=motion.withdraw;
            const auto rot=side?QQuaternion::fromEulerAngles(-11*pull,13*pull,18*pull)*leftRot:grip;
            const auto wrist=side?QVector3D(-.165f,-.116f,-.225f)+
                QVector3D(-.103f,-.163f,.012f)*pull+
                QVector3D(-.025f,.019f,-.014f)*(4*pull*(1-pull)):
                motion.origin+grip.rotatedVector(j[w]-b.gunOrigin-socket);
            const float sign=side?-1.f:1.f;
            auto shoulder=wrist+QVector3D(.41f*sign,-.46f,.82f).normalized()*(upper+lower)*.82f;
            auto arm=solveLeg(shoulder,wrist,upper,lower,{sign*.5f,-.9f,.28f});
            if(side || !motion.sleeve.isNull()){
                // Stage the cropped arm from the wrist. Translate its shoulder
                // along with the elbow so both bind lengths remain unchanged.
                const auto offset=arm.knee-wrist;
                const auto direction=side?QVector3D(-.62f,-.66f,.43f).normalized():
                    (offset.normalized()*(1-std::min(1.f,motion.sleeve.length()))+
                                      motion.sleeve).normalized();
                const auto delta=direction*lower-offset;
                arm.knee+=delta;
                shoulder+=delta;
            }
            animated[h]=arm_detail::skin(j[h],shoulder,arm_detail::between(j[e]-j[h],arm.knee-shoulder,{0,1,0}));
            const auto align=arm_detail::between(j[w]-j[e],arm.ankle-arm.knee,{0,1,0});
            const auto axis=(arm.ankle-arm.knee).normalized();
            const auto twist=rot*align.conjugated();
            const auto q=QQuaternion(twist.scalar(),axis*QVector3D::dotProduct(twist.vector(),axis)).normalized();
            animated[e]=arm_detail::skin(j[e],arm.knee,q*align);
            animated[w]=arm_detail::skin(j[w],arm.ankle,rot);
        }
        const auto arms=frame;
        m_vao.release();m_program.release();
        activeModel().draw("fp_creed",arms,projection,{},0,true,nullptr,nullptr,0,nullptr,&animated,motion.withdraw);
        m_program.bind();m_vao.bind();
        m_program.setUniformValue("vp",projection);m_program.setUniformValue("eye",QVector3D{});
        const auto wrist=animated[17];
        draw("equipped",arms*wrist*transform(b.gunOrigin+socket,QVector3D(1,1,1)*b.gunScale*fit),{1,1,1});
    }
    void drawTables(const fps::Map &map){
        if(!map.supply)return;
        for(size_t i=map.walls.size()-map.spawns.size();i<map.walls.size();++i){
            const auto &box=map.walls[i];
            if((box.center-m_eye).length()>80)continue;
            auto model=fps::visual::transform(qv(box.center));
            draw("supply_table",model,{1,1,1});
            for(int j=0;j<3;++j)
                draw(bareWeaponMeshName(fps::TableOrder[j]),model*m_display[j],{1,1,1});
        }
    }
    QMatrix4x4 m_display[3];
    void fitDisplay(fps::WeaponKind k,const fps::visual::Mesh &mesh){
        auto it=std::find(fps::TableOrder.begin(),fps::TableOrder.end(),k);
        if(it==fps::TableOrder.end() || mesh.empty())return;
        int slot=int(it-fps::TableOrder.begin());
        QVector3D lo(1e4,1e4,1e4),hi=-lo;
        for(auto &v:mesh)for(int i=0;i<3;++i){
            lo[i]=std::min(lo[i],v.position[i]);hi[i]=std::max(hi[i],v.position[i]);
        }
        float scale=std::min({1.f,.93f/(hi.z()-lo.z()),.62f/(hi.y()-lo.y())});
        auto &m=m_display[slot];m.setToIdentity();
        m.translate((slot-1)*.79f,.467f-lo.x()*scale,0);
        m.rotate(90,0,0,1);m.scale(scale);
        m.translate(0,-.5f*(lo.y()+hi.y()),-.5f*(lo.z()+hi.z()));
    }
    fps::visual::Mesh supplyTable(){
        using namespace fps::visual;
        Mesh parts;const auto unit=cube();
        const QVector3D steel(.15,.22,.26),slate(.23,.31,.34),yellow(.91,.62,.16);
        auto box=[&](QVector3D p,QVector3D s,QVector3D color){append(parts,unit,transform(p,s),color);};
        box({0,.4,0},{2.42,.10,1.04},slate);
        box({0,.31,0},{2.36,.09,1.0},steel);
        for(float side:{-1.f,1.f}){
            for(float end:{-1.f,1.f})box({side*1.12f,-.085f,end*.43f},{.10f,.73f,.10f},steel);
            box({side*1.12f,-.30f,0},{.09f,.08f,.89f},slate);
            box({0,.4f,side*.521f},{2.4f,.026f,.005f},yellow);
            box({0,-.225f,side*.43f},{2.25f,.08f,.09f},steel);
        }
        for(int j=-1;j<=1;++j){
            box({.79f*j,.456f,0},{.74f,.012f,.96f},{.095,.14,.165});
            box({.79f*j-.34f,.463f,0},{.015f,.005f,.9f},yellow);
        }
        return parts;
    }
