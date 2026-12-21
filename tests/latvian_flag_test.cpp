#include "lightgraph/integration.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>

using namespace lightgraph::integration;

namespace {

int failures = 0;
#define CHECK(condition) do { if (!(condition)) { \
    std::cerr << __FILE__ << ':' << __LINE__ << " check failed: " #condition "\n"; \
    ++failures; } } while (false)

// Reference projection from the former flag-specific geometry implementation.
template <typename Heptagon>
void checkColors(Heptagon& object, RuntimeState& state, float degrees,
                 uint32_t red, uint32_t white) {
    auto& drawing = state.drawing();
    const auto* geometry = drawing.geometry();
    CHECK(geometry != nullptr);
    if (!geometry) return;
    constexpr double pi = 3.14159265358979323846;
    const auto project = [degrees](auto point) {
        const double angle = degrees * pi / 180.0;
        return -std::sin(angle) * point.x + std::cos(angle) * point.y;
    };
    double minY = std::numeric_limits<double>::max();
    double maxY = -minY;
    for (const auto point : geometry->outline()) {
        minY = std::min(minY, project(point));
        maxY = std::max(maxY, project(point));
    }
    unsigned whitePixels = 0;
    for (uint16_t real = 0; real < object.realPixelCount; ++real) {
        const uint16_t logical = object.translateToLogicalPixel(real);
        const double h = (project(geometry->points()[logical]) - minY) / (maxY - minY);
        const auto color = drawing.layerColor(logical).get();
        CHECK(color == (h >= 0.4 && h < 0.6 ? white : red));
        if (color == white) ++whitePixels;
    }
    CHECK(whitePixels > 0 && whitePixels < object.realPixelCount);
}

void checkState() {
    Heptagon919 object;
    RuntimeState state(object);
    auto* background = state.lightLists[0]->asBgLight();
    CHECK(background != nullptr);
    if (!background) return;

    CHECK(state.drawing().geometry() == nullptr);
    CHECK(state.configureLatvianFlag(15.0f, 0x8A102A, 0xF0F0F0));
    CHECK(state.drawing().geometry() == nullptr);
    background->visible = false;
    state.autoEnabled = true;
    CHECK(state.setLatvianFlag(1));
    CHECK(!background->visible && state.autoEnabled);
    CHECK(state.drawing().mode() == DrawingMode::Drawing);
    const auto revision = state.drawing().status().revision;
    CHECK(state.setLatvianFlag(1));
    CHECK(state.drawing().status().revision == revision);
    checkColors(object, state, 15.0f, 0x8A102A, 0xF0F0F0);

    CHECK(!state.setLatvianFlag(2));
    CHECK(!state.configureLatvianFlag(std::numeric_limits<float>::quiet_NaN(), 0, 0));
    CHECK(!state.configureLatvianFlag(10.0f, -1, 0));
    CHECK(!state.configureLatvianFlag(10.0f, 0x1000000, 0));
    CHECK(!state.configureLatvianFlag(10.0f, 0, 0x1000000));
    CHECK(state.drawing().status().revision == revision);
    checkColors(object, state, 15.0f, 0x8A102A, 0xF0F0F0);

    CHECK(state.setLatvianFlag(0));
    const auto paletteBefore = background->getColor(111);
    CHECK(state.setLatvianFlag(1));
    const auto flagColor = state.drawing().layerColor(111);
    background->maxBri = 127;
    CHECK(state.drawing().layerColor(111).get() == flagColor.dim(127).get());
    background->maxBri = 255;
    CHECK(state.setLatvianFlag(0));
    CHECK(state.drawing().layerColor(111).get() == paletteBefore.get());
    CHECK(state.setLatvianFlag(1));

    background->visible = true;
    state.autoEnabled = false;
    EmitParams effect(M_DEFAULT, 0.0f, 0x00FF00);
    effect.setLength(1);
    effect.from = 0;
    effect.duration = INFINITE_DURATION;
    CHECK(state.emit(effect) > 0);
    state.update();
    const uint16_t effectPixel = object.getIntersection(0, GROUP1)->topPixel;
    const ColorRGB base = state.drawing().layerColor(effectPixel);
    const ColorRGB blended = state.getPixel(effectPixel);
    CHECK(blended.R == static_cast<uint8_t>(base.R / 2));
    CHECK(blended.G == static_cast<uint8_t>((base.G + 255) / 2));
    CHECK(blended.B == static_cast<uint8_t>(base.B / 2));

    auto* changed = object.inter[1][0];
    TopologyIntersectionUpdate update;
    update.numPorts = changed->numPorts;
    update.topPixel = static_cast<uint16_t>(changed->topPixel + 1);
    update.bottomPixel = changed->bottomPixel;
    update.group = changed->group;
    update.allowEndOfLife = changed->allowEndOfLife;
    update.allowEmit = changed->allowEmit;
    CHECK(object.updateIntersection(changed, update));
    CHECK(state.setLatvianFlag(1));
    CHECK(state.drawing().geometry()->topologyRevision() == object.topologyRevision());
    CHECK(state.configureLatvianFlag(450.0f, 0x101010, 0xF0F0F0));
    checkColors(object, state, 90.0f, 0x101010, 0xF0F0F0);

    Line line(300);
    TopologySnapshot snapshot;
    CHECK(line.exportSnapshot(snapshot));
    CHECK(object.importSnapshot(snapshot));
    state.update();
    CHECK(state.drawing().mode() == DrawingMode::Palette);
    CHECK(!state.setLatvianFlag(1));
}

class BoundaryGeometry final : public lightgraph::geometry::GeometryProvider {
public:
    explicit BoundaryGeometry(TopologyObject& object) : GeometryProvider(object) {}
    lightgraph::geometry::GeometryResult refresh() noexcept override {
        geometryRevision_ = sourceTopologyRevision();
        return lightgraph::geometry::GeometryResult::Ready;
    }
    bool compatible() const noexcept override { return true; }
    ArrayView<Point> points() const noexcept override { return {points_, 4}; }
    ArrayView<Point> outline() const noexcept override { return {outline_, 2}; }
private:
    Point points_[4] = {{0, std::nextafter(-0.2f, -1.0f)}, {0, -0.2f},
                       {0, std::nextafter(0.2f, 0.0f)}, {0, 0.2f}};
    Point outline_[2] = {{0, -1}, {0, 1}};
};

class BoundaryObject final : public Line {
public:
    BoundaryObject() : Line(4) {}
    bool supportsLatvianFlag() const override { return true; }
    std::unique_ptr<lightgraph::geometry::GeometryProvider> createGeometry() override {
        setGeometryCreationResult(lightgraph::geometry::GeometryResult::Ready);
        return std::unique_ptr<lightgraph::geometry::GeometryProvider>(new BoundaryGeometry(*this));
    }
};

void checkBandBoundaries() {
    BoundaryObject object;
    RuntimeState state(object);
    CHECK(state.setLatvianFlag(1));
    CHECK(state.drawing().layerColor(0).get() == 0x9E1B34u);
    CHECK(state.drawing().layerColor(1).get() == 0xFFFFFFu);
    CHECK(state.drawing().layerColor(2).get() == 0xFFFFFFu);
    CHECK(state.drawing().layerColor(3).get() == 0x9E1B34u);
}

bool denyCache(lightgraph::memory::Operation operation, const lightgraph::memory::Estimate&,
               void* user) noexcept {
    return operation != lightgraph::memory::Operation::DrawingCache || !*static_cast<bool*>(user);
}

void checkRecovery() {
    Heptagon919 object;
    bool denied = true;
    object.runtimeContext().memoryAdmission = {denyCache, &denied};
    RuntimeState state(object);
    CHECK(state.configureLatvianFlag(17.0f, 0x123456, 0xFFFFFF));
    CHECK(state.setLatvianFlag(0));
    CHECK(!state.setLatvianFlag(1));
    CHECK(state.drawing().mode() == DrawingMode::Palette);
    denied = false;
    CHECK(state.setLatvianFlag(1));
    checkColors(object, state, 17.0f, 0x123456, 0xFFFFFF);
    CHECK(state.setLatvianFlag(0));
    CHECK(state.drawing().setFill(0x0000FF) == DrawingResult::Applied);
    CHECK(state.drawing().setEnabled(true) == DrawingResult::Applied);
    CHECK(state.setLatvianFlag(0));
    CHECK(state.drawing().mode() == DrawingMode::Drawing);
    CHECK(state.drawing().layerColor(0).get() == 0x0000FFu);
    CHECK(state.drawing().setComposite(DrawingPlacement::Overlay, BLEND_NORMAL, true) ==
          DrawingResult::Applied);
    CHECK(state.setLatvianFlag(1));
    CHECK(state.drawing().placement() == DrawingPlacement::Background);
    CHECK(!state.drawing().clipToContent());
}

void checkOtherObjects() {
    Heptagon3024 object;
    RuntimeState state(object);
    CHECK(state.setLatvianFlag(1));
    checkColors(object, state, 0.0f, 0x9E1B34, 0xFFFFFF);
    for (const float angle : {17.0f, 90.0f, -45.0f}) {
        CHECK(state.configureLatvianFlag(angle, 0x9E1B34, 0xFFFFFF));
        checkColors(object, state, angle, 0x9E1B34, 0xFFFFFF);
    }
    RuntimeState recreated(object);
    CHECK(recreated.drawing().mode() == DrawingMode::Palette);
    CHECK(recreated.drawing().geometry() == nullptr);

    Line line(300);
    RuntimeState lineState(line);
    CHECK(!lineState.setLatvianFlag(1));
    CHECK(!lineState.configureLatvianFlag(0.0f, 0x9E1B34, 0xFFFFFF));
}

} // namespace

int main() {
    checkState();
    checkOtherObjects();
    checkBandBoundaries();
    checkRecovery();
    return failures == 0 ? 0 : 1;
}
