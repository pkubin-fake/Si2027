    std::map<QString,QString> peerCatalog;
    struct AimState {float rise=0,pitch=0; unsigned serial=0;};
    std::map<fps::Id,AimState> peerAim;
    bool maskPass=false;
    std::unique_ptr<QOpenGLFramebufferObject> maskFbo;
    struct ReadSlot {GLuint pbo=0; GLsync fence=nullptr;quint64 stamp=0;QString key;};
    ReadSlot slotsRead[2];
    quint64 maskSerial=0,acceptedSerial=0;
    QString maskKey;
    QElapsedTimer sampleClock;
    std::array<unsigned char,3328> occupancy{};
    void freeMask(){
        maskFbo.reset();
        auto *gl=QOpenGLContext::currentContext()->extraFunctions();
        for(auto &s:slotsRead){
            if(s.fence)gl->glDeleteSync(s.fence);
            if(s.pbo)glDeleteBuffers(1,&s.pbo);
        }
    }
    float tilePixels(float depth)const{
        return 1080.f*m_worldVp.row(1).toVector3D().length()/std::max(.01f,depth);
    }
    void captureMask(int w,int h){
        if(((!m_dmaAllowed||!m_dmaEnabled)&&!qEnvironmentVariableIsSet("PEER_PHOTO"))||entering()){occupancy.fill(0);maskKey.clear();return;}
        const fps::Player *other=nullptr;
        for(auto &[id,a]:m_session.view().players)if(id!=m_session.playerId()){other=&a;break;}
        const auto &targets=m_session.view().targets;
        if(!other&&targets.empty()){occupancy.fill(0);maskKey.clear();return;}
        auto pos=qv(other?other->position:targets.front().position);
        auto clip=m_worldVp*QVector4D(pos+QVector3D(0,1,0),1);
        QString key=other?QString::fromStdString(other->appearance)+QString::number(other->id):activeModel().asset().assetId;
        if(key!=maskKey){maskKey=key;occupancy.fill(0);acceptedSerial=maskSerial;sampleClock.invalidate();}
        auto *gl=QOpenGLContext::currentContext()->extraFunctions();
        ReadSlot *avail=nullptr;
        for(auto &s:slotsRead){
            if(s.fence){
                auto status=gl->glClientWaitSync(s.fence,0,0);
                if(status==GL_TIMEOUT_EXPIRED)continue;
                gl->glDeleteSync(s.fence);s.fence=nullptr;
                if(status!=GL_WAIT_FAILED&&s.stamp>acceptedSerial&&s.key==key){
                    glBindBuffer(GL_PIXEL_PACK_BUFFER,s.pbo);
                    auto data=static_cast<unsigned char*>(gl->glMapBufferRange(GL_PIXEL_PACK_BUFFER,0,128*208,GL_MAP_READ_BIT));
                    if(data){
                        occupancy.fill(0);
                        for(int y=0;y<208;++y)for(int x=0;x<128;++x)
                            if(data[(207-y)*128+x])occupancy[16*y+x/8]|=1u<<(x%8);
                        gl->glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
                        acceptedSerial=s.stamp;
                        if(qEnvironmentVariableIsSet("PEER_PHOTO")&&other&&peerAim[other->id].rise>.99f){
                            static bool once=false;
                            if(!once){QFile out(QString("mask%1.bin").arg(m_duelSlot));if(out.open(QIODevice::WriteOnly))out.write((const char*)occupancy.data(),occupancy.size());once=true;}
                        }
                    }
                    glBindBuffer(GL_PIXEL_PACK_BUFFER,0);
                }
            }
            avail=&s;
        }
        if(!avail||(sampleClock.isValid()&&sampleClock.elapsed()<(other?25:90)))return;
        if(other&&(clip.w()<.1f||std::abs(clip.x())>clip.w()+2||std::abs(clip.y())>clip.w()+2))return;
        sampleClock.restart();
        if(!maskFbo)maskFbo=std::make_unique<QOpenGLFramebufferObject>(128,208,QOpenGLFramebufferObject::CombinedDepthStencil);
        if(!maskFbo->isValid())return;
        auto &s=*avail;
        auto save=m_worldVp;
        QMatrix4x4 crop;
        if(other){
            float span=tilePixels(clip.w());
            crop.scale(1280.f/span,720.f/span,1.f);crop.translate(-clip.x()/clip.w(),-clip.y()/clip.w(),0);
            m_worldVp=crop*save;
        }else{
            // A single static training dummy rig is shared at different depths.
            auto c=pos+QVector3D(0,1,0);
            QMatrix4x4 view;view.lookAt(c-(save.row(3).toVector3D().normalized()*5),c,{0,1,0});
            crop.ortho(-1.5f,1.5f,-1.5f,1.5f,.1f,10.f);m_worldVp=crop*view;
        }
        maskFbo->bind();glViewport(0,0,128,208);
        glEnable(GL_STENCIL_TEST);glStencilMask(255);glClearStencil(0);
        glClear(GL_DEPTH_BUFFER_BIT|GL_STENCIL_BUFFER_BIT);
        glStencilFunc(GL_ALWAYS,1,255);glStencilOp(GL_KEEP,GL_KEEP,GL_REPLACE);
        maskPass=true;
        drawWorldCharacter(pos,other?float(other->yaw):180.f,other?other->weapon:fps::WeaponKind::Rifle,
            other?&m_worldLocomotion[other->id].state():nullptr,false,other);
        maskPass=false;
        glDisable(GL_STENCIL_TEST);glStencilOp(GL_KEEP,GL_KEEP,GL_KEEP);
        if(!s.pbo){glGenBuffers(1,&s.pbo);glBindBuffer(GL_PIXEL_PACK_BUFFER,s.pbo);
            glBufferData(GL_PIXEL_PACK_BUFFER,128*208,nullptr,GL_STREAM_READ);}
        else glBindBuffer(GL_PIXEL_PACK_BUFFER,s.pbo);
        glReadPixels(0,0,128,208,GL_STENCIL_INDEX,GL_UNSIGNED_BYTE,nullptr);
        glBindBuffer(GL_PIXEL_PACK_BUFFER,0);
        s.fence=gl->glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE,0);s.stamp=++maskSerial;s.key=key;
        glBindFramebuffer(GL_FRAMEBUFFER,renderFramebuffer());glViewport(0,0,w,h);
        m_worldVp=save;m_program.setUniformValue("vp",save);
    }
