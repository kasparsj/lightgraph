#ifndef PACKAGES_LIGHTGRAPH_SRC_RUNTIME_RUNTIMELIGHT_H_
#define PACKAGES_LIGHTGRAPH_SRC_RUNTIME_RUNTIMELIGHT_H_

#pragma once

#include "../Globals.h"
#include "../core/Types.h"
#include "../core/Limits.h"
#include "../../vendor/ofxEasing/ofxEasing.h"
#include <cstddef>

class LightList;
class Model;
class Behaviour;
class Owner;
class Port;

class RuntimeLight
{

  public:

    uint16_t idx;
    uint8_t maxBri;
  private:
    friend class Owner;
    enum class Routing : uint8_t { Idle, Updating, Forwarded };
    Routing routing = Routing::Idle;

  public:
    LightList *list;
    Port *inPort = 0;
    Port *outPort = 0;
    Port *outPorts[OUT_PORTS_MEMORY] = {0}; // 4 bytes * 7
    int8_t outPortsInt[OUT_PORTS_MEMORY] = {-1};
    int16_t pixel1 = -1;
#if LIGHTGRAPH_FRACTIONAL_RENDERING
    uint8_t pixel1Weight = FULL_BRIGHTNESS;
    int16_t pixel2 = -1;
    uint8_t pixel2Weight = 0;
#endif
    bool isExpired = false;
    float position;
    uint16_t bri = 255;
    uint8_t brightness = 0;
    const Owner *owner = 0;
    uint32_t lifeMillis = 0; // for RuntimeLight this is offsetMillis

    RuntimeLight(LightList* const list, uint16_t idx = 0, uint8_t maxBri = 255) : idx(idx), maxBri(maxBri), list(list) {
        position = -1;
    }
    virtual ~RuntimeLight() = default;

    void setInPort(Port* const port) {
      inPort = port;
    }
    Port* getOutPort(uint8_t intersectionId) const;
    void setOutPort(Port* const port, int8_t intersectionId = -1);
    void resetPixels();
    void update();
    virtual void nextFrame();
    virtual bool shouldExpire() const;

    RuntimeLight* getPrev() const;
    RuntimeLight* getNext() const;
    virtual const Model* getModel() const;
    virtual const Behaviour* getBehaviour() const;
    virtual float getSpeed() const;
    virtual ofxeasing::function getEasing() const;
    virtual float getFadeSpeed() const;
    virtual uint32_t getLife() const;
    virtual void setDuration(uint32_t /*durMillis*/) {}
    virtual ColorRGB getColor() const;
    virtual void setColor(ColorRGB /*color*/) {}
    virtual uint8_t getBrightness() const;
    virtual ColorRGB getPixelColorAt(int16_t pixel) const;
    virtual ColorRGB getPixelColor() const;
    uint16_t writePixels(uint16_t* buffer, size_t capacity) const;
    uint16_t getListId() const;
    LightgraphRuntimeContext& runtimeContext();
    const LightgraphRuntimeContext& runtimeContext() const;
    void setRenderedPixel(uint16_t pixel);
#if LIGHTGRAPH_FRACTIONAL_RENDERING
    void setRenderedPixelWeighted(uint16_t pixel, uint8_t weight);
    void setRenderedPixels(uint16_t primaryPixel, uint16_t secondaryPixel, uint8_t secondaryWeight);
    void setRenderedPixelsWeighted(uint16_t primaryPixel,
                                   uint8_t primaryWeight,
                                   uint16_t secondaryPixel,
                                   uint8_t secondaryWeight);
    bool hasSecondaryPixel() const;
    uint8_t getPrimaryPixelWeight() const;
#endif

  private:
    uint16_t setPixel1(uint16_t* buffer, size_t capacity) const;
    uint16_t setSegmentPixels(uint16_t* buffer, size_t capacity) const;
    uint16_t setLinkPixels(uint16_t* buffer, size_t capacity) const;
};

#endif  // PACKAGES_LIGHTGRAPH_SRC_RUNTIME_RUNTIMELIGHT_H_
