// SPDX-License-Identifier: Apache-2.0

#include <cstddef>

enum uibcDeviceType : unsigned int {
    UIBC_SOURCE,
    UIBC_SINK,
};

class UIBCInterface {
  public:
    static UIBCInterface* createInstance(uibcDeviceType type);
};

// The vendor libraries define both constructors and expect 24-byte objects.
class UIBCSourceInterface : public UIBCInterface {
  public:
    UIBCSourceInterface();

  private:
    alignas(void*) std::byte state[24];
};

class UIBCSinkInterface : public UIBCInterface {
  public:
    UIBCSinkInterface();

  private:
    alignas(void*) std::byte state[24];
};

static_assert(sizeof(UIBCSourceInterface) == 24);
static_assert(sizeof(UIBCSinkInterface) == 24);

UIBCInterface* UIBCInterface::createInstance(uibcDeviceType type) {
    switch (type) {
        case UIBC_SOURCE:
            return new UIBCSourceInterface();
        case UIBC_SINK:
            return new UIBCSinkInterface();
        default:
            return nullptr;
    }
}
