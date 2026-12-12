// SPDX-License-Identifier: Apache-2.0

#include <android/log.h>

#include <cstdint>
#include <memory>
#include <string>

namespace qc2 {

extern uint32_t gC2LogLevel;
enum class ComponentKind : uint32_t;
enum class QC2Status : int32_t { InvalidArgument = -1, Ok = 0 };

class QC2ComponentObserver {
  public:
    static QC2Status Create(const std::string&, ComponentKind, unsigned int,
                            std::unique_ptr<QC2ComponentObserver>* observer);
    virtual ~QC2ComponentObserver();
    virtual void onStarted() = 0;
    virtual void onStopped() = 0;
    virtual void onReleased() = 0;
    virtual void onTripped() = 0;
    virtual void onError() = 0;
};

QC2ComponentObserver::~QC2ComponentObserver() = default;

QC2Status QC2ComponentObserver::Create(
        const std::string&, ComponentKind, unsigned int,
        std::unique_ptr<QC2ComponentObserver>* observer) {
    if (!observer) return QC2Status::InvalidArgument;
    observer->reset();
    return QC2Status::Ok;
}

class QC2DefaultCompObserver : public QC2ComponentObserver {
  public:
    QC2DefaultCompObserver(const std::string& name, ComponentKind kind, unsigned int id);
    ~QC2DefaultCompObserver() override;
    void onStarted() override;
    void onStopped() override;
    void onReleased() override;
    void onTripped() override;
    void onError() override;

  private:
    [[maybe_unused]] unsigned int id_;
    std::string name_;
    [[maybe_unused]] ComponentKind kind_;
};

static_assert(sizeof(QC2DefaultCompObserver) == 48);

QC2DefaultCompObserver::QC2DefaultCompObserver(const std::string& name, ComponentKind kind,
                                             unsigned int id)
    : id_(id), name_(name), kind_(kind) {}

QC2DefaultCompObserver::~QC2DefaultCompObserver() = default;

static void logEvent(const char* event) {
    const auto level = gC2LogLevel;
    if ((level & 8) && (!(level >> 24) || (level & (1u << 24)))) {
        __android_log_print(ANDROID_LOG_DEBUG, nullptr, "QC2DefaultCompObserver: %s", event);
    }
}

void QC2DefaultCompObserver::onStarted() { logEvent(__func__); }
void QC2DefaultCompObserver::onStopped() { logEvent(__func__); }
void QC2DefaultCompObserver::onReleased() { logEvent(__func__); }
void QC2DefaultCompObserver::onTripped() { logEvent(__func__); }
void QC2DefaultCompObserver::onError() { logEvent(__func__); }

}  // namespace qc2
