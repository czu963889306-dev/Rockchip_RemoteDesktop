// Moving bands with a small frame counter, observed through the normal web viewer.
#include <QGuiApplication>
#include <QOpenGLFunctions>
#include <QOpenGLShaderProgram>
#include <QOpenGLWindow>
#include <QSurfaceFormat>
#include <QTimer>
#include <QVector2D>

class MotionWindow : public QOpenGLWindow, protected QOpenGLFunctions {
    QOpenGLShaderProgram shader;
    unsigned frame = 0;
    void initializeGL() override {
        initializeOpenGLFunctions();
        const char *fragment = R"(
            precision highp float;
            uniform vec2 dimensions;
            uniform float counter, phase;
            void main() {
                vec2 pos=gl_FragCoord.xy/dimensions-0.5;
                float color=.32+.25*abs(2.*fract(gl_FragCoord.x/96.-phase)-1.);
                if(pos.x>=0. && pos.x<8./120. && pos.y>=0. && pos.y<.02) {
                    float slot=floor(pos.x*120.);
                    float bit=slot<2. ? slot : mod(floor(counter/exp2(slot-2.)),2.);
                    color=mix(.16,.84,bit);
                }
                gl_FragColor=vec4(color,color,color,1.);
            })";
        if (!shader.addShaderFromSourceCode(
                QOpenGLShader::Vertex,
                "attribute highp vec2 pos; void main(){gl_Position=vec4(pos,0.,1.);}") ||
            !shader.addShaderFromSourceCode(QOpenGLShader::Fragment, fragment) || !shader.link())
            qFatal("Unable to build the motion shader");
        shader.bind();
        qInfo("OpenGL renderer: %s", glGetString(GL_RENDERER));
    }
    void paintGL() override {
        static const GLfloat vertices[] = {-1, -1, 3, -1, -1, 3};
        const int position = shader.attributeLocation("pos");
        shader.enableAttributeArray(position);
        shader.setAttributeArray(position, GL_FLOAT, vertices, 2);
        shader.setUniformValue("dimensions",
                               QVector2D(width() * devicePixelRatio(), height() * devicePixelRatio()));
        shader.setUniformValue("counter", float(frame % 64));
        shader.setUniformValue("phase", float(frame % 30) / 30);
        ++frame;
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }

  public:
    MotionWindow() {
        connect(this, &QOpenGLWindow::frameSwapped, this, [this] { update(); });
    }
};

int main(int argc, char **argv) {
    QGuiApplication app(argc, argv);
    QSurfaceFormat format;
    format.setRenderableType(QSurfaceFormat::OpenGLES);
    format.setVersion(2, 0);
    format.setSwapInterval(1);
    MotionWindow window;
    window.setFormat(format);
    window.showFullScreen();
    QTimer::singleShot(25000, &app, &QCoreApplication::quit);
    return app.exec();
}
