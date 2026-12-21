#ifndef PACKAGES_LIGHTGRAPH_SRC_OBJECTS_HEPTAGONSTAR_H_
#define PACKAGES_LIGHTGRAPH_SRC_OBJECTS_HEPTAGONSTAR_H_

#pragma once

#include <cstddef>
#include <memory>

#include "../core/Types.h"
#include "../core/Limits.h"
#include "../Random.h"
#include "../geometry/GeometryProvider.h"
#include "../topology/TopologyObject.h"

enum HeptagonStarModel {
    M_DEFAULT = 0,
    M_STAR = 1,
    M_OUTER_SUN = 2,
    M_INNER_TRIS = 3,
    M_SMALL_STAR = 4,
    M_INNER_SUN = 5,
    M_SPLATTER = 6,
    M_FIRST = M_DEFAULT,
    M_LAST = M_SPLATTER,
};

class HeptagonStar : public TopologyObject {

  public:
  
    HeptagonStar(uint16_t pixelCount, uint16_t firstStripPixelCount)
        : TopologyObject(pixelCount), firstStripPixelCount_(firstStripPixelCount) {
    }
    
    ~HeptagonStar() override;
    
    bool isMirrorSupported() override { return true; }
    uint16_t* getMirroredPixels(uint16_t pixel, Owner* mirrorFlipEmitter, bool mirrorRotate) override;
    uint8_t getStarSegmentIndex(uint16_t pixel) const;
    float getProgressOnStarSegment(uint8_t pathIndex, uint16_t pixel) const;
    uint16_t getPixelOnStarSegment(uint8_t pathIndex, float perc) const;
    bool supportsGeometry() const override { return true; }
    bool supportsLatvianFlag() const override { return true; }
    std::unique_ptr<lightgraph::geometry::GeometryProvider> createGeometry() override;
    // todo: implement getXYZ
    
    EmitParams getModelParams(int model) const override {
        if (model <= HeptagonStarModel::M_LAST) {
            return EmitParams(static_cast<int8_t>(model), Random::randomSpeed());
        }
        else { // key '8' and up
            EmitParams params(M_STAR);
            params.colorChangeGroups |= GROUP1;
            return params;
        }
    }
    std::optional<EmitParams> getParams(char command) const override {
        switch (command) {
            case '+': {
                EmitParams params(M_SPLATTER, Random::randomSpeed());
                params.linked = false;
                params.duration = max(1, (int) (Random::MAX_SPEED/params.speed) + 1) * EmitParams::frameMs();
                return params;
            }
            case '*': {
                // works reliably with M_STAR, other models might or might not work
                EmitParams params(M_STAR);
                params.speed = 0;
                params.fadeSpeed = 1;
                params.fadeThresh = 127;
                params.order = LIST_ORDER_RANDOM;
                params.behaviourFlags |= B_POS_CHANGE_FADE;
                return params;
            }
            case '-': { // emitBounce
                EmitParams params(M_STAR);
                params.behaviourFlags |= B_FORCE_BOUNCE;
                return params;
            }
            case 'd': {
                EmitParams params(M_STAR, 0.5f);
                params.setLength(3);
                params.from = 1;
                params.duration = INFINITE_DURATION;
                return params;
            }
            default:
                return TopologyObject::getParams(command);
        }
    }

  protected:
    static constexpr uint8_t kSegmentCount = 7;

    struct BridgePlacement {
        uint16_t fromPixel;
        uint16_t toPixel;
    };

    struct IntersectionPlacement {
        uint16_t topPixel;
        int16_t bottomPixel;
    };

    struct LayoutDescriptor {
        const BridgePlacement* outerBridges;
        const IntersectionPlacement* middleIntersections;
        const IntersectionPlacement* innerIntersections;
        const PixelGap* gaps;
        std::size_t gapCount;
    };

    void setupLayout(const LayoutDescriptor& descriptor);

  private:
    uint16_t mirrorPixels[3];
    uint16_t firstStripPixelCount_;

};

#endif  // PACKAGES_LIGHTGRAPH_SRC_OBJECTS_HEPTAGONSTAR_H_
