#pragma once
#include <QTcpServer>
#include <QHostAddress>
#include <QTcpSocket>
#include <QLocalServer>
#include <QLocalSocket>
#include <QElapsedTimer>
#include <QPainter>
#include <QOpenGLFunctions>
#include <QTimer>
#include <functional>
#include <algorithm>

// Local game-only video transport. The network controller is carried by SSH.
class RemoteRenderTest final : public QObject {
public:
    QLocalServer videoServer;
    QTcpServer inputServer;
    QLocalSocket *video=nullptr;
    QTcpSocket *input=nullptr;
    QByteArray rx,pixels;
    QElapsedTimer clock,reportClock;
    quint32 probe=0,frame=0;
    quint64 sent=0,dropped=0,painted=0;
    double nextSendMs=0;
    bool externallyPaced=qEnvironmentVariableIntValue("FPS_STREAM_OFFSCREEN")!=0;
    int fps=30;
    QString videoPath=qEnvironmentVariable("FPS_STREAM_VIDEO_SOCKET","/tmp/bfps-remote-video.sock");
    int inputPort=qEnvironmentVariableIntValue("FPS_STREAM_INPUT_PORT");
    double readbackMs=0;
    std::function<void(int,int,int,int)> state;
    std::function<void(int)> key;
    std::function<void()> probeMotion;
    std::function<void()> extraStats;
    std::function<void(int,int,int)> pointer;
    std::function<void()> connected;
    QElapsedTimer lastInput;
    QTimer safety;
    double clientFps=0,clientRtt=0;
    bool production=qEnvironmentVariableIntValue("FPS_REMOTE_RENDER")!=0;
    bool diagnostics=qEnvironmentVariableIntValue("FPS_STREAM_DIAGNOSTICS")!=0 || !production;
    bool inputTimedOut=false;
    explicit RemoteRenderTest(QObject *parent=nullptr):QObject(parent) {
        fps=std::clamp(qEnvironmentVariableIntValue("FPS_STREAM_FPS"),10,90);
        if(inputPort<=0)inputPort=56101;
        QLocalServer::removeServer(videoPath);
        if(!videoServer.listen(videoPath) ||
           !inputServer.listen(QHostAddress::LocalHost,quint16(inputPort)))
            qFatal("REMOTE_TEST_PORT_ERROR");
        clock.start(); reportClock.start();
        lastInput.start();
        safety.setInterval(100);
        connect(&safety,&QTimer::timeout,this,[this]{
            if(lastInput.elapsed()>500 && !inputTimedOut && state){state(0,0,0,0);inputTimedOut=true;qInfo("STREAM_INPUT_TIMEOUT released=1");}
        });
        safety.start();
        connect(&videoServer,&QLocalServer::newConnection,this,[this]{
            auto *p=videoServer.nextPendingConnection();
            if(video){p->disconnectFromServer();p->deleteLater();return;}
            video=p;
            connect(p,&QLocalSocket::disconnected,this,[this,p]{video=nullptr;p->deleteLater();});
            qInfo("REMOTE_VIDEO_CONNECTED");
        });
        connect(&inputServer,&QTcpServer::newConnection,this,[this]{
            auto *p=inputServer.nextPendingConnection();
            if(input){p->disconnectFromHost();p->deleteLater();return;}
            input=p; input->setSocketOption(QAbstractSocket::LowDelayOption,1);clientFps=clientRtt=0;
            if(connected)connected();
            connect(p,&QTcpSocket::readyRead,this,[this]{
                rx+=input->readAll();
                if(rx.size()>16384){input->abort();rx.clear();return;}
                int n;
                while((n=rx.indexOf('\n'))>=0){
                    auto args=rx.left(n).simplified().split(' ');rx.remove(0,n+1);
                    if(args.size()==6 && args[0]=="S" && state){
                        lastInput.restart();
                        inputTimedOut=false;
                        state(args[2].toInt(),args[3].toInt(),args[4].toInt(),args[5].toInt());
                    }
                    else if(args.size()==2 && args[0]=="K" && key)
                        key(args[1].toInt());
                    else if(args.size()==4 && args[0]=="M" && pointer)
                        pointer(args[1].toInt(),args[2].toInt(),args[3].toInt());
                    else if(args.size()==3 && args[0]=="T"){
                        clientFps=std::clamp(args[1].toDouble(),0.,240.);
                        clientRtt=std::clamp(args[2].toDouble(),0.,10000.);
                    } else if(args.size()==2 && args[0]=="P"){
                        probe=args[1].toUInt();if(probeMotion)probeMotion();
                    } else if(args.size()==2 && args[0]=="Q"){
                        input->write("A "+args[1]+"\n");input->flush();
                    }
                }
            });
            connect(p,&QTcpSocket::disconnected,this,[this,p]{
                input=nullptr;rx.clear();clientFps=clientRtt=0;if(state)state(0,0,0,0);p->deleteLater();qInfo("REMOTE_INPUT_DISCONNECTED");
            });
            qInfo("REMOTE_INPUT_CONNECTED");
        });
    }
    ~RemoteRenderTest() override {
        safety.stop();
        // Accepted sockets belong to server members. Stop callbacks before
        // QByteArray/state members and the owning game controls are destroyed.
        if(input){QObject::disconnect(input,nullptr,this,nullptr);input->abort();}
        if(video){
            QObject::disconnect(video,nullptr,this,nullptr);
            video->disconnectFromServer();
            if(video->state()!=QLocalSocket::UnconnectedState)video->waitForDisconnected(1000);
        }
        inputServer.close();videoServer.close();
    }
    void marker(QPainter &p){
        ++frame;++painted;
        if(!diagnostics)return;
        const quint64 bits=(quint64(0xa55a)<<32)|(quint64(frame&65535)<<16)|(probe&65535);
        p.save();p.setPen(Qt::NoPen);
        for(int i=0;i<48;++i)
            p.fillRect(i*8,0,8,12,((bits>>(47-i))&1)?Qt::white:Qt::black);
        p.restore();
    }
    void capture(QOpenGLFunctions *gl,int w,int h){
        const double now=clock.nsecsElapsed()/1e6;
        if(video && (externallyPaced || now>=nextSendMs)){
            nextSendMs=std::max(nextSendMs+1000./fps,now-1000./fps);
            if(video->bytesToWrite()>0){++dropped;}
            else{
                pixels.resize(w*h*3);
                gl->glPixelStorei(GL_PACK_ALIGNMENT,1);
                QElapsedTimer readTimer;readTimer.start();
                gl->glReadPixels(0,0,w,h,GL_RGB,GL_UNSIGNED_BYTE,pixels.data());
                readbackMs+=readTimer.nsecsElapsed()/1e6;
                gl->glPixelStorei(GL_PACK_ALIGNMENT,4);
                video->write(pixels);video->flush();++sent;
            }
        }
        if(reportClock.elapsed()>=2000){
            const double seconds=reportClock.restart()/1000.;
            qInfo("REMOTE_HOST_STATS paint_fps=%.2f sent_fps=%.2f skipped=%llu readback_avg_ms=%.2f",
                  painted/seconds,sent/seconds,(unsigned long long)dropped,readbackMs/std::max<quint64>(1,sent));
            readbackMs=0;
            sent=dropped=painted=0;
            if(extraStats)extraStats();
            qInfo("STREAM_CLIENT_TELEMETRY fps=%.2f rtt=%.2f",clientFps,clientRtt);
        }
    }
};
