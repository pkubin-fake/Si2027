#pragma once
#include <QPainter>
#include <QStringList>
#include <functional>
#include <array>
#include <cmath>
#include <algorithm>

// Painted into the game framebuffer so the board sees the actual settings UI.
class StreamSettingsPanel {
public:
    int mode=0,zone=0,scope=2,smooth=0,overlay=1;
    bool together()const{return mode==1 && overlay;}
    QRectF overlayButton;
    QString label()const{return together()?QStringLiteral("自瞄+透视"):QStringList{"透视","自瞄","子弹必中"}.value(mode);}
    int rows()const{return !dmaAllowed?6:mode==1?10:7;}
    bool visible=false;
    bool dmaAllowed=true;
    std::function<void(int,double)> changed;
    std::function<void()> close;
    std::array<QRectF,10> tracks;
    QRectF resume,reset;
    std::array<QRectF,4> equipment{};
    bool incendiary=false,flash=false,busy=false;
    std::function<void()> dragFinished;
    bool held=false;
    int dragging=-1;
    static constexpr double minimum=.005989866431403959;
    void pointer(int x,int y,int buttons,int width,int height){
        if(!visible){held=false;dragging=-1;return;}
        const QPointF point(x*width/10000.,y*height/10000.);
        const bool down=buttons&1;
        if(down && !held){
            for(int i=0;i<4;++i)if(equipment[i].contains(point)){
                held=true;
                if(!busy && changed)changed(12+i,1);
                return;
            }
            if(resume.contains(point)){if(close)close();}
            else if(dmaAllowed && mode==1 && overlayButton.contains(point)){if(changed)changed(11,1);}
            else if(reset.contains(point)){if(changed)changed(6,0);}
            else for(int row=0;row<rows();++row)if(tracks[row].adjusted(-6,-3,6,3).contains(point)){
                if(row<3)dragging=row;
                else if(changed && (row!=5 || dmaAllowed))changed(row>=6?row+1:row,point.x()<tracks[row].center().x()?-1:1);
                break;
            }
        }
        if(dragging>=0){
            const auto r=tracks[dragging];
            const double t=std::clamp((point.x()-r.left())/r.width(),0.,1.);
            if(changed)changed(dragging,dragging==0?minimum*std::pow(3./minimum,t):dragging==1?.1+1.9*t:55+45*t);
        }
        if(!down && dragging>=0){dragging=-1;if(dragFinished)dragFinished();}
        held=down;
    }
    void paint(QPainter &p,int w,int h,double sens,double vertical,double fov,
               const QStringList &weapons,int weapon,const QStringList &characters,int character,
               bool dma,double clientFps,double rtt,bool allowDma=true){
        dmaAllowed=allowDma;
        if(!visible)return;
        p.save();p.setRenderHint(QPainter::Antialiasing,true);
        p.fillRect(QRect(0,0,w,h),QColor(3,9,16,185));
        const int pw=std::min(w-48,790),ph=std::min(h-32,628);
        const QRect panel((w-pw)/2,(h-ph)/2,pw,ph);
        p.setPen(QPen(QColor("#294255"),1));p.setBrush(QColor("#0d1927"));p.drawRoundedRect(panel,16,16);
        const int left=panel.left()+30,right=panel.right()-30;
        p.setPen(QColor("#64e3c1"));p.setFont(QFont("Sans Serif",10,QFont::Bold));
        p.drawText(left,panel.top()+32,QStringLiteral("硅基2027：智械危机"));
        p.setPen(QColor("#eef6ff"));p.setFont(QFont("Sans Serif",23,QFont::Bold));
        p.drawText(left,panel.top()+70,QStringLiteral("设置与控制"));
        p.setPen(QColor("#89a4ba"));p.setFont(QFont("Sans Serif",10));
        p.drawText(left,panel.top()+96,QStringLiteral("松开滑块保存  ·  客户端 %1 FPS  ·  控制回传 %2 ms").arg(clientFps,0,'f',0).arg(rtt,0,'f',0));
        const int rowHeight=std::max(38,(ph-238)/(dmaAllowed?10:6)),top=panel.top()+114;
        const QStringList names={QStringLiteral("鼠标灵敏度"),QStringLiteral("垂直灵敏度"),QStringLiteral("视野角"),QStringLiteral("选择武器"),QStringLiteral("选择角色"),"DMA 总开关","辅助模式","瞄准部位","搜索范围","跟随方式"};
        const double values[]={std::log(std::clamp(sens,minimum,3.)/minimum)/std::log(3./minimum),(vertical-.1)/1.9,(fov-55.)/45.};
        for(int i=0;i<rows();++i){
            int y=top+i*rowHeight;
            p.setPen(QColor("#d5e3f0"));p.setFont(QFont("Sans Serif",11));p.drawText(left,y+17,names[i]);
            tracks[i]=QRectF(left+155,y+5,pw-300,16);
            const auto r=tracks[i];
            if(i<3){
                p.setPen(Qt::NoPen);p.setBrush(QColor("#26394c"));p.drawRoundedRect(r,7,7);
                auto filled=r;filled.setWidth(r.width()*std::clamp(values[i],0.,1.));
                p.setBrush(QColor("#64e3c1"));p.drawRoundedRect(filled,7,7);
                p.setBrush(QColor("#ecfff9"));p.drawEllipse(QPointF(r.left()+r.width()*values[i],r.center().y()),7,7);
                p.setPen(QColor("#e0f9f2"));
                QString value=i==0?QString::number(sens,'f',6):i==1?QString::number(vertical,'f',2)+" ×":QString::number(fov,'f',1)+"°";
                p.drawText(QRect(right-105,y-1,110,30),Qt::AlignRight|Qt::AlignVCenter,value);
            }else{
                tracks[i]=QRectF(left+155,y-7,pw-216,36);
                p.setBrush(QColor("#172b3c"));p.setPen(QColor("#355269"));p.drawRoundedRect(tracks[i],6,6);
                p.setPen(QColor(i==5&&dma?"#ffe2a1":"#cbdce9"));
                QString value=i==6?label():i==7?QStringList{"头部","胸部","随机"}.value(zone):i==8?QStringList{"画面内","前方","全方向"}.value(scope):i==9?QString(smooth?"平滑":"瞬间"):i==3?weapons.value(weapon):i==4?characters.value(character):!dmaAllowed?QStringLiteral("此玩家未启用DMA"):dma?QStringLiteral("已开启 · P键切换"):QStringLiteral("已关闭 · P键切换");
                p.drawText(tracks[i].adjusted(8,0,-8,0),Qt::AlignCenter,QStringLiteral("‹    %1    ›").arg(value));
            }
        }
        if(dmaAllowed && mode!=1){
            p.setPen(QColor("#91d9ca"));
            p.drawText(left,top+7*rowHeight+20,QStringLiteral("切换模式自动开启 DMA，按 P 关闭或重新开启。"));
        }
        const int ey=panel.bottom()-118;
        const QStringList items={"手雷","燃烧瓶","烟雾弹","闪光弹"};
        for(int i=0;i<4;i++){
            int x=left+(i/2)*375;
            if(!(i%2)){
                p.setFont(QFont("Sans Serif",11,QFont::Bold));p.setPen(QColor("#8fe9d4"));
                p.drawText(QRect(x,ey,40,36),Qt::AlignCenter,i==0?"G":"V");
            }
            auto &r=equipment[i];r=QRectF(x+44+(i%2)*155,ey,148,36);
            bool on=(i%2)==int(i<2?incendiary:flash);
            p.setPen(QColor(on?"#64e3c1":"#355269"));p.setBrush(QColor(on?"#174f49":"#172b3c"));
            p.drawRoundedRect(r,6,6);
            p.setFont(QFont("Sans Serif",10,on?QFont::Bold:QFont::Normal));
            p.setPen(QColor(busy?"#86939c":on?"#96ffdf":"#cbdce9"));
            p.drawText(r,Qt::AlignCenter,items[i]);
        }
        reset=QRectF(left,panel.bottom()-71,150,42);resume=QRectF(right-190,panel.bottom()-71,190,42);
        p.setPen(QColor("#355269"));p.setBrush(QColor("#172b3c"));p.drawRoundedRect(reset,7,7);
        p.setPen(QColor("#d3e1ef"));p.drawText(reset,Qt::AlignCenter,QStringLiteral("重置视角参数"));
        p.setPen(Qt::NoPen);p.setBrush(QColor("#64e3c1"));p.drawRoundedRect(resume,7,7);
        p.setPen(QColor("#09271f"));p.setFont(QFont("Sans Serif",11,QFont::Bold));p.drawText(resume,Qt::AlignCenter,QStringLiteral("继续游戏  /  ESC"));
        if(dmaAllowed && mode==1){
            overlayButton=QRectF(panel.center().x()-135,panel.bottom()-71,230,42);
            p.setBrush(QColor(overlay?"#174f49":"#172b3c"));
            p.setPen(QColor(overlay?"#64e3c1":"#aebfcc"));
            p.drawRoundedRect(overlayButton,7,7);
            p.drawText(overlayButton,Qt::AlignCenter,overlay?QStringLiteral("同时开启透视    开"):QStringLiteral("同时开启透视    关"));
        }
        p.setPen(QColor("#7894aa"));p.setFont(QFont("Sans Serif",9));
        p.drawText(left,panel.bottom()-12,busy?QStringLiteral("投掷结束后可更换装备"):QStringLiteral("G / V 取投掷物 · 按住左键蓄力，松开投出 · P 切换 DMA · F12 退出"));
        p.restore();
    }
};
