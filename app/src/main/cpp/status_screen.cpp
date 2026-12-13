#include "status_screen.h"

#include <cstdint>
#include <vector>

#include "log.h"

namespace {

// One triangle covering the viewport; the bitmap's first row (its top) is at t = 0.
constexpr char kVertexShader[] = R"(#version 300 es
out vec2 uv;
void main() {
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
    uv = vec2(p.x, 1.0 - p.y);
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)";

constexpr char kFragmentShader[] = R"(#version 300 es
precision mediump float;
in vec2 uv;
uniform sampler2D tex;
out vec4 color;
void main() { color = texture(tex, uv); }
)";

GLuint Compile(GLenum type, const char* source) {
    GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);
    GLint ok = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512] = {};
        glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
        LOGE("status screen: shader compile failed: %s", log);
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

bool ClearJavaException(JNIEnv* env, const char* what) {
    if (!env->ExceptionCheck()) return false;
    env->ExceptionDescribe();
    env->ExceptionClear();
    LOGE("status screen: %s threw", what);
    return true;
}

}  // namespace

void StatusScreen::AttachJava(JNIEnv* env, jobject activity) {
    env_ = env;
    // App classes aren't visible to FindClass on a native thread: go through Context.getClassLoader().
    jclass activity_class = env->GetObjectClass(activity);
    jmethodID get_loader = env->GetMethodID(activity_class, "getClassLoader", "()Ljava/lang/ClassLoader;");
    jobject loader = env->CallObjectMethod(activity, get_loader);
    jclass loader_class = env->FindClass("java/lang/ClassLoader");
    jmethodID load_class = env->GetMethodID(loader_class, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;");
    jstring name = env->NewStringUTF("dev.xrconsole.StatusCard");
    auto card = static_cast<jclass>(env->CallObjectMethod(loader, load_class, name));
    if (!ClearJavaException(env, "loading dev.xrconsole.StatusCard") && card) {
        render_ = env->GetStaticMethodID(card, "render", "(Ljava/nio/ByteBuffer;III)Z");
        if (ClearJavaException(env, "StatusCard.render lookup")) render_ = nullptr;
        if (render_) card_class_ = static_cast<jclass>(env->NewGlobalRef(card));
    }
    if (card) env->DeleteLocalRef(card);
    env->DeleteLocalRef(name);
    env->DeleteLocalRef(loader_class);
    if (loader) env->DeleteLocalRef(loader);
    env->DeleteLocalRef(activity_class);
    if (!render_) LOGW("status screen: StatusCard unavailable, showing a plain screen");
}

void StatusScreen::Show(ANativeWindow* window, ScreenStatus status) {
    if (!window) return;
    if (surface_ != EGL_NO_SURFACE && has_status_ && status_ == status) return;

    if (surface_ == EGL_NO_SURFACE) {
        surface_ = eglCreateWindowSurface(display_, config_, window, nullptr);
        if (surface_ == EGL_NO_SURFACE) {
            LOGE("status screen: eglCreateWindowSurface failed: 0x%x", eglGetError());
            return;
        }
    }
    if (!eglMakeCurrent(display_, surface_, surface_, context_)) {
        LOGE("status screen: eglMakeCurrent failed: 0x%x", eglGetError());
        return;
    }

    EGLint width = 0, height = 0;
    eglQuerySurface(display_, surface_, EGL_WIDTH, &width);
    eglQuerySurface(display_, surface_, EGL_HEIGHT, &height);
    glViewport(0, 0, width, height);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);

    if (!DrawCard(width, height, status)) {
        glClearColor(20 / 255.0f, 20 / 255.0f, 20 / 255.0f, 1.0f);  // graphite canvas
        glClear(GL_COLOR_BUFFER_BIT);
    }

    eglSwapBuffers(display_, surface_);
    eglMakeCurrent(display_, pbuffer_, pbuffer_, context_);
    has_status_ = true;
    status_ = status;
}

bool StatusScreen::DrawCard(int width, int height, ScreenStatus status) {
    if (!env_ || !render_ || width <= 0 || height <= 0) return false;
    std::vector<uint8_t> pixels(static_cast<size_t>(width) * height * 4);
    jobject buffer = env_->NewDirectByteBuffer(pixels.data(), static_cast<jlong>(pixels.size()));
    if (!buffer) {
        ClearJavaException(env_, "NewDirectByteBuffer");
        return false;
    }
    const jboolean ok =
        env_->CallStaticBooleanMethod(card_class_, render_, buffer, width, height, static_cast<jint>(status));
    env_->DeleteLocalRef(buffer);
    if (ClearJavaException(env_, "StatusCard.render") || !ok) return false;
    if (!EnsureProgram()) return false;

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, texture_);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    glUseProgram(program_);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glUseProgram(0);
    glBindTexture(GL_TEXTURE_2D, 0);
    const GLenum err = glGetError();
    if (err != GL_NO_ERROR) {
        LOGE("status screen: GL error 0x%x drawing the card", err);
        return false;
    }
    return true;
}

bool StatusScreen::EnsureProgram() {
    if (program_) return true;
    GLuint vs = Compile(GL_VERTEX_SHADER, kVertexShader);
    GLuint fs = Compile(GL_FRAGMENT_SHADER, kFragmentShader);
    if (!vs || !fs) {
        if (vs) glDeleteShader(vs);
        if (fs) glDeleteShader(fs);
        return false;
    }
    GLuint program = glCreateProgram();
    glAttachShader(program, vs);
    glAttachShader(program, fs);
    glLinkProgram(program);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint linked = GL_FALSE;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) {
        LOGE("status screen: program link failed");
        glDeleteProgram(program);
        return false;
    }
    glUseProgram(program);
    glUniform1i(glGetUniformLocation(program, "tex"), 0);
    glUseProgram(0);

    glGenTextures(1, &texture_);
    glBindTexture(GL_TEXTURE_2D, texture_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);
    program_ = program;
    return true;
}

void StatusScreen::Release() {
    if (surface_ == EGL_NO_SURFACE) return;
    eglMakeCurrent(display_, pbuffer_, pbuffer_, context_);
    eglDestroySurface(display_, surface_);  // not current, so this disconnects from the window now
    surface_ = EGL_NO_SURFACE;
    has_status_ = false;
}
