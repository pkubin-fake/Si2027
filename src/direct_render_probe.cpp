#include "mesh.h"
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QMatrix4x4>
#include <QOpenGLBuffer>
#include <QOpenGLFunctions>
#include <QOpenGLShaderProgram>
#include <QOpenGLVertexArrayObject>
#include <QOpenGLWindow>
#include <QPainter>
#include <QSurfaceFormat>
#include <QTextStream>
#include <QTimer>
#include <algorithm>
#include <cmath>
#include <map>

namespace {
struct Range {
    int first = 0;
    int count = 0;
};

class DirectRenderProbe final : public QOpenGLWindow, protected QOpenGLFunctions {
  public:
    explicit DirectRenderProbe(int seconds) : m_seconds(seconds) {
        m_driver.setTimerType(Qt::PreciseTimer);
        m_driver.setInterval(8);
        connect(&m_driver, &QTimer::timeout, this, [this] { update(); });
        m_driver.start();
        m_wall.start();
    }

  protected:
    void initializeGL() override {
        initializeOpenGLFunctions();
        const QByteArray prefix = context()->isOpenGLES()
                                      ? QByteArray("#version 300 es\nprecision highp float;\n")
                                      : QByteArray("#version 330 core\n");
        const QByteArray vertex = prefix + R"(
layout(location=0) in vec3 position;
layout(location=1) in vec3 normal;
layout(location=2) in vec3 color;
uniform mat4 model;uniform mat4 vp;uniform mat3 normalMatrix;uniform vec3 tint;
out vec3 vNormal;out vec3 vColor;out vec3 vWorld;
void main(){vec4 world=model*vec4(position,1.0);vWorld=world.xyz;vNormal=normalize(normalMatrix*normal);vColor=color*tint;gl_Position=vp*world;}
)";
        const QByteArray fragment = prefix + R"(
in vec3 vNormal;in vec3 vColor;in vec3 vWorld;out vec4 fragColor;
uniform vec3 eye;
void main(){vec3 N=normalize(vNormal);float d=max(dot(N,normalize(vec3(-0.35,0.85,0.45))),0.0);vec3 lit=vColor*(0.48+0.52*d);float fog=clamp(length(vWorld-eye)*0.0035,0.0,0.55);fragColor=vec4(mix(lit,vec3(0.12,0.19,0.25),fog),1.0);}
)";
        if (!m_program.addShaderFromSourceCode(QOpenGLShader::Vertex, vertex) ||
            !m_program.addShaderFromSourceCode(QOpenGLShader::Fragment, fragment) ||
            !m_program.link()) {
            qFatal("DIRECT_PROBE_SHADER_ERROR: %s", qPrintable(m_program.log()));
        }

        fps::visual::Mesh all;
        auto add = [&](const QString &name, const fps::visual::Mesh &mesh) {
            m_ranges[name] = {int(all.size()), int(mesh.size())};
            all.insert(all.end(), mesh.begin(), mesh.end());
        };
        m_map = fps::Map::training();
        add("scene", fps::visual::scenery(m_map));
        add("soldier", fps::visual::soldierLow());
        add("cube", fps::visual::cube());

        m_buffer.create();
        m_vao.create();
        m_vao.bind();
        m_buffer.bind();
        m_buffer.setUsagePattern(QOpenGLBuffer::StaticDraw);
        m_buffer.allocate(all.data(), int(all.size() * sizeof(fps::visual::Vertex)));
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(fps::visual::Vertex),
                              reinterpret_cast<void *>(offsetof(fps::visual::Vertex, position)));
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(fps::visual::Vertex),
                              reinterpret_cast<void *>(offsetof(fps::visual::Vertex, normal)));
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, sizeof(fps::visual::Vertex),
                              reinterpret_cast<void *>(offsetof(fps::visual::Vertex, color)));
        m_vao.release();
        m_buffer.release();
        m_renderer = QString::fromLatin1(reinterpret_cast<const char *>(glGetString(GL_RENDERER)));
    }

    void paintGL() override {
        QElapsedTimer paint;
        paint.start();
        const qint64 now = m_wall.nsecsElapsed();
        if (m_measuring && m_lastPaintNs > 0)
            m_intervals.push_back((now - m_lastPaintNs) / 1000000.0);
        m_lastPaintNs = now;

        glViewport(0, 0, width() * devicePixelRatio(), height() * devicePixelRatio());
        glClearColor(.12f, .19f, .25f, 1.f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        glEnable(GL_DEPTH_TEST);
        glEnable(GL_CULL_FACE);
        m_program.bind();
        m_vao.bind();

        QMatrix4x4 projection;
        projection.perspective(78.f, float(width()) / std::max(1, height()), .06f, 400.f);
        QMatrix4x4 view;
        view.lookAt({0, 2.2f, 18.f}, {0, 1.f, 0}, {0, 1, 0});
        m_program.setUniformValue("vp", projection * view);
        m_program.setUniformValue("eye", QVector3D{0, 2.2f, 18.f});
        draw("scene", QMatrix4x4{}, {1, 1, 1});
        for (const auto &target : m_map.targets) {
            QMatrix4x4 model;
            model.translate(float(target.x), float(target.y), float(target.z));
            model.rotate(180, 0, 1, 0);
            draw("soldier", model, {1.2f, .92f, .62f});
        }
        draw("cube", fps::visual::transform({.32f, -.25f, -1.2f}, {.10f, .10f, .48f}),
             {.20f, .26f, .29f});
        m_vao.release();
        m_program.release();
        glDisable(GL_CULL_FACE);
        glDisable(GL_DEPTH_TEST);

        if (qEnvironmentVariableIntValue("FPS_DIRECT_PROBE_HUD") != 0) {
            QPainter painter(this);
            painter.setPen(Qt::white);
            painter.drawText(QRect(20, 20, width() - 40, 60), Qt::AlignLeft | Qt::AlignTop,
                             QStringLiteral("DIRECT OPENGL WINDOW · %1×%2").arg(width()).arg(height()));
            painter.end();
        }

        if (m_measuring) {
            ++m_frames;
            m_paintMs.push_back(paint.nsecsElapsed() / 1000000.0);
            if (m_measure.elapsed() >= m_seconds * 1000) {
                report();
                QTimer::singleShot(0, QCoreApplication::instance(), &QCoreApplication::quit);
            }
        } else if (m_wall.elapsed() >= 1200) {
            m_measuring = true;
            m_measure.start();
            m_lastPaintNs = 0;
        }
    }

  private:
    void draw(const QString &name, const QMatrix4x4 &model, const QVector3D &tint) {
        const auto range = m_ranges.at(name);
        m_program.setUniformValue("model", model);
        m_program.setUniformValue("normalMatrix", model.normalMatrix());
        m_program.setUniformValue("tint", tint);
        glDrawArrays(GL_TRIANGLES, range.first, range.count);
    }

    void report() {
        auto paints = m_paintMs;
        auto intervals = m_intervals;
        std::sort(paints.begin(), paints.end());
        std::sort(intervals.begin(), intervals.end());
        const auto p99 = [](const QVector<double> &values) {
            if (values.isEmpty())
                return 0.;
            return values[int(std::llround((values.size() - 1) * .99))];
        };
        double paintTotal = 0, intervalTotal = 0;
        for (double value : paints)
            paintTotal += value;
        for (double value : intervals)
            intervalTotal += value;
        const double elapsed = m_measure.elapsed() / 1000.;
        QTextStream(stdout)
            << "DIRECT_PROBE renderer=" << m_renderer << " frames=" << m_frames
            << " elapsed_s=" << QString::number(elapsed, 'f', 3)
            << " fps=" << QString::number(m_frames / elapsed, 'f', 3)
            << " paint_avg_ms="
            << QString::number(paintTotal / std::max<qsizetype>(1, paints.size()), 'f', 3)
            << " paint_p99_ms=" << QString::number(p99(paints), 'f', 3)
            << " frame_interval_avg_ms="
            << QString::number(intervalTotal / std::max<qsizetype>(1, intervals.size()), 'f', 3)
            << " frame_interval_p99_ms=" << QString::number(p99(intervals), 'f', 3) << '\n';
    }

    int m_seconds = 8;
    bool m_measuring = false;
    int m_frames = 0;
    qint64 m_lastPaintNs = 0;
    QString m_renderer;
    fps::Map m_map;
    std::map<QString, Range> m_ranges;
    QOpenGLShaderProgram m_program;
    QOpenGLBuffer m_buffer{QOpenGLBuffer::VertexBuffer};
    QOpenGLVertexArrayObject m_vao;
    QTimer m_driver;
    QElapsedTimer m_wall;
    QElapsedTimer m_measure;
    QVector<double> m_paintMs;
    QVector<double> m_intervals;
};
} // namespace

int main(int argc, char **argv) {
    QSurfaceFormat format;
    format.setRenderableType(QSurfaceFormat::OpenGL);
    format.setVersion(3, 3);
    format.setProfile(QSurfaceFormat::CoreProfile);
    format.setDepthBufferSize(24);
    format.setSwapInterval(0);
    QSurfaceFormat::setDefaultFormat(format);
    QGuiApplication app(argc, argv);
    int seconds = 8;
    if (argc > 1)
        seconds = std::clamp(QString::fromLocal8Bit(argv[1]).toInt(), 2, 120);
    DirectRenderProbe window(seconds);
    window.showFullScreen();
    return app.exec();
}
