static void tidalBones(const QString &key,const CharacterPose &pose,JointPalette &palette,QOpenGLShaderProgram &program){
    QMatrix4x4 cloth[6];
    if(pose.tidal){
        const auto &b=pose.rig.bind;
        if(!key.startsWith("fp_")){
            QMatrix4x4 yaw;
            yaw.rotate(key=="world_creed"?-6.f:key.endsWith("_pistol")?-12.f:0.f,0,1,0);
            for(int i=0;i<15;++i)palette[i]=palette[i]*yaw;
        }
        for(int side=0;side<2;++side){
            float sign=side?-1.f:1.f;
            QVector3D rest[]={ {sign*.139f,1.343f,-.03f},{sign*.18f,1.14f,-.046f},{sign*.265f,.97f,-.103f} };
            int root=15+side*3;
            for(int n=0;n<2;++n){
                int i=root+n;
                auto axis=rest[n+1]-rest[n],ray=b[i+1]-b[i];
                auto rot=QQuaternion::rotationTo(axis,ray);
                // Only stretch along the bone, preserving the puff radius.
                auto unit=axis.normalized();
                QMatrix4x4 stretch;
                for(int a=0;a<3;++a)for(int c=0;c<3;++c)
                    stretch(a,c)+=unit[a]*unit[c]*(ray.length()/axis.length()-1);
                QMatrix4x4 bind;bind.translate(b[i]);bind.rotate(rot);bind*=stretch;bind.translate(-rest[n]);
                cloth[side*2+n]=palette[i]*bind;
                if(n==1){
                    QMatrix4x4 cuff;cuff.translate(b[i+1]);
                    if(key.startsWith("fp_")){
                        cuff.translate(-ray.normalized()*(key=="fp_pistol"?.022f:.013f));
                        cuff.scale(key=="fp_pistol"?.78f:.86f);
                    }
                    cuff.rotate(rot);cuff.translate(-rest[2]);
                    cloth[4+side]=palette[i]*cuff;
                }
            }
        }
    }
    program.setUniformValueArray(program.uniformLocation("joints[80]"),cloth,6);
}
