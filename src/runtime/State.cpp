#include "State.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <new>
#include <memory>

#include "../core/Platform.h"
#include "../topology/TopologyObject.h"
#include "../topology/Model.h"
#include "Behaviour.h"
#include "BgLight.h"
#include "EmitParams.h"
#include "LightListBuild.h"
#include "LightList.h"
#include "../rendering/Palettes.h"
#include "../Globals.h"
#include "../drawing/DrawingRuntime.h"


EmitParams State::autoParams(EmitParams::DEFAULT_MODEL, RANDOM_SPEED);

State::AllocationCheckpoint State::allocationCheckpoint = nullptr;

namespace {

size_t checkpointAllocation(bool admitted,
                            const char* stage,
                            size_t count,
                            size_t elementSize) {
    if (State::allocationCheckpoint != nullptr) {
        State::allocationCheckpoint(stage, count * elementSize);
    }
    return admitted ? count : 0;
}

uint8_t clampReservedTailSlots(uint8_t slots) {
    if (MAX_LIGHT_LISTS <= 1) {
        return 0;
    }
    if (slots >= MAX_LIGHT_LISTS) {
        return static_cast<uint8_t>(MAX_LIGHT_LISTS - 1);
    }
    return slots;
}

ColorRGB scaleColorByWeight(const ColorRGB& color, uint8_t weight) {
    return ColorRGB(
        static_cast<uint8_t>((static_cast<uint16_t>(color.R) * weight + 127u) / 255u),
        static_cast<uint8_t>((static_cast<uint16_t>(color.G) * weight + 127u) / 255u),
        static_cast<uint8_t>((static_cast<uint16_t>(color.B) * weight + 127u) / 255u));
}

bool expiredForLengthControl(const LightList* list) {
    if (list == nullptr) {
        return true;
    }
    if (list->lengthMode == lightgraph::LengthMode::Centered) {
        return list->lifeMillis < INFINITE_DURATION &&
               list->runtimeContext().nowMillis >= list->lifeMillis;
    }
    for (uint16_t i = 0; i < list->numLights; ++i) {
        const RuntimeLight* light = list->lights[i];
        if (light == nullptr) {
            continue;
        }
        if (!light->isExpired) {
            return false;
        }
    }
    return true;
}

} // namespace

State::State(TopologyObject& obj) : object(obj) {
    const auto estimate = lightgraph::memory::estimateStateInitialization(
        obj.pixelCount, LIGHTGRAPH_FRACTIONAL_RENDERING != 0);
    initializationAdmitted = lightgraph::memory::admitted(
        obj.runtimeContext().memoryAdmission, lightgraph::memory::Operation::RuntimeState, estimate);
    if (!initializationAdmitted) {
        initializationResult = InitializationResult::AdmissionDenied;
        checkpointAllocation(false, "state.complete", 0, 0);
        return;
    }
#if defined(__cpp_exceptions) || defined(__EXCEPTIONS)
    try {
#endif
    pixelValuesR.assign(checkpointAllocation(true, "state.pixelValuesR", obj.pixelCount, sizeof(uint16_t)), 0);
    pixelValuesG.assign(checkpointAllocation(true, "state.pixelValuesG", obj.pixelCount, sizeof(uint16_t)), 0);
    pixelValuesB.assign(checkpointAllocation(true, "state.pixelValuesB", obj.pixelCount, sizeof(uint16_t)), 0);
    pixelDiv.assign(checkpointAllocation(true, "state.pixelDiv", obj.pixelCount, sizeof(uint8_t)), 0);
    geometricOccupancy.assign(checkpointAllocation(
        true, "state.geometricOccupancy", (static_cast<size_t>(obj.pixelCount) + 7u) / 8u,
        sizeof(uint8_t)), 0);
    renderPixelScratch.assign(checkpointAllocation(
        true, "state.renderPixelScratch", static_cast<size_t>(obj.pixelCount) + 3u,
        sizeof(uint16_t)), 0);
#if LIGHTGRAPH_FRACTIONAL_RENDERING
    listPixelValuesR.assign(checkpointAllocation(true, "state.listPixelValuesR", obj.pixelCount, sizeof(uint8_t)), 0);
    listPixelValuesG.assign(checkpointAllocation(true, "state.listPixelValuesG", obj.pixelCount, sizeof(uint8_t)), 0);
    listPixelValuesB.assign(checkpointAllocation(true, "state.listPixelValuesB", obj.pixelCount, sizeof(uint8_t)), 0);
    listTouchedPixels.reserve(checkpointAllocation(
        true, "state.listTouchedPixels", obj.pixelCount, sizeof(uint16_t)));
#endif
    checkpointAllocation(true, "state.beforeBackground", 0, 0);
    if (!constructBackground(0) || !hasRequiredFrameBuffers()) {
        failInitializationAllocation();
        checkpointAllocation(false, "state.complete", 0, 0);
        return;
    }
    BgLight* background = lightLists[0] != nullptr ? lightLists[0]->asBgLight() : nullptr;
    if (background != nullptr) {
        drawingRuntime_.initialize(object, *background);
    }
    initializationResult = InitializationResult::Ready;
#if defined(__cpp_exceptions) || defined(__EXCEPTIONS)
    } catch (const std::bad_alloc&) {
        failInitializationAllocation();
    }
#endif
    checkpointAllocation(ready(), "state.complete", 0, 0);
}

void State::failInitializationAllocation() noexcept {
    drawingRuntime_.shutdown();
    for (LightList*& list : lightLists) {
        delete list;
        list = nullptr;
    }
    totalLights = 0;
    totalLightLists = 0;
    pixelValuesR.clear(); pixelValuesG.clear(); pixelValuesB.clear(); pixelDiv.clear();
    geometricOccupancy.clear(); renderPixelScratch.clear();
#if LIGHTGRAPH_FRACTIONAL_RENDERING
    listPixelValuesR.clear(); listPixelValuesG.clear(); listPixelValuesB.clear();
    listTouchedPixels.clear();
#endif
    initializationResult = InitializationResult::AllocationFailed;
    lightgraphReportAllocationFailure(
        object.runtimeContext(), LightgraphAllocationFailureSite::StateSetupException, 0, 0);
}

State::~State() {
    drawingRuntime_.shutdown();
    for (uint8_t i = 0; i < MAX_LIGHT_LISTS; i++) {
        if (lightLists[i] != NULL) {
            delete lightLists[i];
            lightLists[i] = NULL;
        }
    }
}

lightgraph::drawing::DrawingRuntime& State::drawing() {
    drawingRuntime_.synchronize(object,
        ready() && lightLists[0] != nullptr ? lightLists[0]->asBgLight() : nullptr);
    return drawingRuntime_;
}

const lightgraph::drawing::DrawingRuntime& State::drawing() const {
    drawingRuntime_.synchronize(object,
        ready() && lightLists[0] != nullptr ? lightLists[0]->asBgLight() : nullptr);
    return drawingRuntime_;
}

bool State::setLatvianFlag(int enabled) {
    if ((enabled != 0 && enabled != 1) || !ready() || lightLists[0] == nullptr ||
        !lightLists[0]->asBgLight() || (enabled == 1 && !object.supportsLatvianFlag())) {
        return false;
    }
    return drawing().setLatvianFlag(enabled == 1);
}

bool State::configureLatvianFlag(float degrees, int64_t red, int64_t white) {
    if (!ready() || lightLists[0] == nullptr || !object.supportsLatvianFlag() ||
        red < 0 || red > 0xFFFFFF || white < 0 || white > 0xFFFFFF) {
        return false;
    }
    auto* background = lightLists[0]->asBgLight();
    return background && drawing().configureLatvianFlag(*background, degrees,
        static_cast<uint32_t>(red), static_cast<uint32_t>(white));
}

uint8_t State::randomModel() {
  return static_cast<uint8_t>(floor(LG_RANDOM(static_cast<float>(object.models.size()))));
}

ColorRGB State::paletteColor(uint8_t index, uint8_t /*maxBrightness*/) {
    Palette palette = getPalette(currentPalette);
    return Palette::wrapColors(index, 60, palette.getRGBColors(), palette.getWrapMode());
}

void State::autoEmit(unsigned long ms) {
    if (ready() && autoEnabled && nextEmit <= ms) {
        emit(autoParams);
        nextEmit = ms + Random::randomNextEmit();
    }
}

bool State::admitMemory(lightgraph::memory::Operation operation,
                        const lightgraph::memory::Estimate& estimate) {
    if (lightgraph::memory::admitted(object.runtimeContext().memoryAdmission, operation, estimate)) {
        return true;
    }
    recordMemoryRejection(operation, estimate, MemoryRejectionReason::Admission);
    LG_LOGF("emit rejected: memory admission failed (%u bytes, largest %u)\n",
            static_cast<unsigned>(estimate.peakBytes),
            static_cast<unsigned>(estimate.largestBlock));
    return false;
}

void State::recordMemoryRejection(lightgraph::memory::Operation operation,
                                  const lightgraph::memory::Estimate& estimate,
                                  MemoryRejectionReason reason) noexcept {
    if (emitMemoryRejections < std::numeric_limits<uint32_t>::max()) {
        ++emitMemoryRejections;
    }
    lastEmitRejection.operation = operation;
    lastEmitRejection.peakBytes = estimate.peakBytes;
    lastEmitRejection.largestBlock = estimate.largestBlock;
    lastEmitRejection.reason = reason;
}

void State::recordEmitAllocationFailure(
    lightgraph::memory::Operation operation,
    const lightgraph::memory::Estimate& estimate) noexcept {
    recordMemoryRejection(operation, estimate, MemoryRejectionReason::AllocationFailure);
}

int8_t State::emit(EmitParams &params) {
    lastEmitFailure = EmitFailure::None;
    if (!ready()) {
        lastEmitFailure = EmitFailure::NotReady;
        return -1;
    }
    if (!std::isfinite(params.speed) ||
        (params.visibleLength.has_value() && !std::isfinite(*params.visibleLength))) {
        lastEmitFailure = EmitFailure::InvalidArgument;
        LG_LOGLN("emit failed: numeric inputs must be finite");
        return -1;
    }
    if (params.lengthMode != lightgraph::LengthMode::Legacy &&
        params.lengthMode != lightgraph::LengthMode::Centered) {
        lastEmitFailure = EmitFailure::InvalidArgument;
        LG_LOGLN("emit failed: invalid length mode");
        return -1;
    }
    if (params.lengthMode == lightgraph::LengthMode::Centered &&
        (!params.length.has_value() || *params.length == 0)) {
        lastEmitFailure = EmitFailure::InvalidArgument;
        LG_LOGLN("emit failed: centered length requires explicit capacity");
        return -1;
    }

    const size_t paletteStops = params.palette.size();
    const bool hasColorRule = params.palette.getColorRule() >= 0;
    const lightgraph::memory::Estimate parameterEstimate =
        lightgraph::memory::estimateEmitParameters(paletteStops, hasColorRule);
    if (!admitMemory(lightgraph::memory::Operation::EmitParameters, parameterEstimate)) {
        lastEmitFailure = EmitFailure::AdmissionDenied;
        return -1;
    }

#if defined(__cpp_exceptions) || defined(__EXCEPTIONS)
    try {
#endif
        EmitParams resolved(params);
        if (resolved.speed < 0.0f) {
            resolved.speed = resolved.getSpeed();
        }
        if (!resolved.length.has_value()) {
            resolved.length = resolved.getLength();
        }
        if (resolved.duration == 0) {
            resolved.duration = resolved.getDuration();
        }
        if (resolved.model < 0) {
            resolved.model = static_cast<int8_t>(randomModel());
        }
        return emitResolved(resolved);
#if defined(__cpp_exceptions) || defined(__EXCEPTIONS)
    } catch (const std::bad_alloc&) {
        lastEmitFailure = EmitFailure::AllocationFailed;
        recordEmitAllocationFailure(lightgraph::memory::Operation::EmitParameters, parameterEstimate);
        lightgraphReportAllocationFailure(
            object.runtimeContext(), LightgraphAllocationFailureSite::StateSetupException, 0, 0);
        return -1;
    }
#endif
}

int8_t State::emitResolved(EmitParams &params) {
    if (params.lengthMode == lightgraph::LengthMode::Centered) {
        const uint16_t capacity = *params.length;
        const float visibleLength = params.visibleLength.value_or(static_cast<float>(capacity));
        if (params.noteId == 0 || params.order != LIST_ORDER_SEQUENTIAL || !params.linked ||
            (params.behaviourFlags & (B_RENDER_SEGMENT | B_FILL_EASE | B_EMIT_FROM_CONN)) != 0 ||
            !std::isfinite(visibleLength) || visibleLength < 0.0f ||
            visibleLength > static_cast<float>(capacity) || object.hasExternalPorts()) {
            lastEmitFailure = EmitFailure::InvalidArgument;
            LG_LOGLN("emit failed: invalid centered-length configuration");
            return -1;
        }
        params.trail = 0;
        params.visibleLength = visibleLength;
    }
    uint8_t which = params.model >= 0 ? params.model : randomModel();
    Model *model = object.getModel(which);
    if (model == NULL) {
        lastEmitFailure = EmitFailure::InvalidModel;
        LG_LOGF("emit failed, model %d not found\n", which);
        return -1;
    }
    int8_t index = getOrCreateList(params);
    if (index > -1) {
        LightList* const existing = lightLists[index];
        const bool hadCountedList = (existing != NULL && existing->emitter != NULL);
        const uint16_t oldLights = (existing != NULL) ? existing->numLights : 0;

        LightList* replacement = setupListFrom(static_cast<uint8_t>(index), params);
        if (replacement == NULL) {
            return -1;
        }

        replacement->model = model;
        Owner *emitter = getEmitter(model, replacement->behaviour, params);
        if (emitter == NULL) {
            lastEmitFailure = EmitFailure::NoEmitterAvailable;
            LG_LOGF("emit failed, no free emitter %d %d.\n", params.getEmit(), params.getEmitGroups(model->emitGroups));
            delete replacement;
            return -1;
        }
        if (hadCountedList) {
            if (totalLights >= oldLights) {
                totalLights = static_cast<uint16_t>(totalLights - oldLights);
            } else {
                totalLights = 0;
            }
            if (totalLightLists > 0) {
                totalLightLists--;
            }
        }
        if (existing != NULL) {
            delete existing;
        }
        lightLists[index] = replacement;
        doEmit(emitter, replacement, params);
        #ifdef LG_OSC_REPLY
        LG_OSC_REPLY(index);
        #endif
    }
    return index;
}

int8_t State::getOrCreateList(EmitParams &params) {
    if (!ready()) {
        lastEmitFailure = EmitFailure::NotReady;
        return -1;
    }
    if (params.noteId > 0) {
        int8_t listIndex = findList(params.noteId);
        if (listIndex > -1) {
            return listIndex;
        }
    }
    const uint8_t localSlotsEndExclusive = getLocalSlotEndExclusive();
    for (uint8_t i = 0; i < localSlotsEndExclusive; i++) {
        if (lightLists[i] == NULL) {
            return i;
        }
    }
    LG_LOGF("emit failed: no free local light lists (%d, reserved tail=%d)\n",
            localSlotsEndExclusive,
            clampReservedTailSlots(reservedTailSlots));
    lastEmitFailure = EmitFailure::NoFreeLightList;
    return -1;
}

LightList* State::setupListFrom(uint8_t i, EmitParams &params) {
    if (!ready()) {
        lastEmitFailure = EmitFailure::NotReady;
        return nullptr;
    }
    LightList* lightList = lightLists[i];
    uint16_t oldLen = (lightList != NULL ? lightList->length : 0);
    uint16_t oldLights = (lightList != NULL ? lightList->numLights : 0);
    const bool hadCountedList = (lightList != NULL && lightList->emitter != NULL);
    const uint16_t countedOldLights = hadCountedList ? oldLights : 0;
    const float resolvedSpeed = params.getSpeed();
    const lightgraph::memory::EmitSpan span = lightgraph::memory::resolveEmitSpan(
        params.getLength(),
        oldLen,
        resolvedSpeed,
        params.trail,
        params.lengthMode == lightgraph::LengthMode::Centered,
        params.order == LIST_ORDER_SEQUENTIAL,
        params.linked,
        params.behaviourFlags);
    const uint16_t newLen = span.length;
    const uint32_t candidateLightsWide = span.lightCount;
    if (candidateLightsWide > std::numeric_limits<uint16_t>::max()) {
        lastEmitFailure = EmitFailure::CapacityExceeded;
        LG_LOGF("emit failed, candidate light count overflow (%u)\n",
                static_cast<unsigned>(candidateLightsWide));
        return nullptr;
    }
    const uint16_t candidateLights = static_cast<uint16_t>(candidateLightsWide);
    const uint32_t retainedLights = (totalLights >= countedOldLights)
                                        ? static_cast<uint32_t>(totalLights - countedOldLights)
                                        : 0U;
    if (retainedLights + candidateLights > MAX_TOTAL_LIGHTS) {
        lastEmitFailure = EmitFailure::CapacityExceeded;
        LG_LOGF("emit failed, %u is over max %d lights\n",
                static_cast<unsigned>(retainedLights + candidateLights), MAX_TOTAL_LIGHTS);
        return nullptr;
    }
    const bool contiguous = params.lengthMode == lightgraph::LengthMode::Centered;
    const lightgraph::memory::Estimate estimate = lightgraph::memory::estimateEmitCandidate(
        candidateLights,
        params.palette.size(),
        params.palette.getColorRule() >= 0,
        contiguous);
    if (!admitMemory(lightgraph::memory::Operation::Emit, estimate)) {
        lastEmitFailure = EmitFailure::AdmissionDenied;
        return nullptr;
    }

#if defined(__cpp_exceptions) || defined(__EXCEPTIONS)
    try {
#endif
        const lightlist_build::Spec spec = lightlist_build::makeSpecFromEmitParams(params, newLen);
        const lightlist_build::AllocationMode allocation = contiguous
            ? lightlist_build::AllocationMode::ContiguousLights
            : lightlist_build::AllocationMode::DefaultHeap;
        LightList* candidate =
            lightlist_build::buildLightList(spec, lightlist_build::makeStateEmitPolicy(allocation),
                                            &object.runtimeContext());
        if (candidate == nullptr) {
            lastEmitFailure = EmitFailure::AllocationFailed;
            recordEmitAllocationFailure(lightgraph::memory::Operation::Emit, estimate);
        }
        return candidate;
#if defined(__cpp_exceptions) || defined(__EXCEPTIONS)
    } catch (const std::bad_alloc&) {
        lastEmitFailure = EmitFailure::AllocationFailed;
        recordEmitAllocationFailure(lightgraph::memory::Operation::Emit, estimate);
        lightgraphReportAllocationFailure(
            object.runtimeContext(), LightgraphAllocationFailureSite::StateSetupException, candidateLights, newLen);
        return nullptr;
    }
#endif
}

Owner* State::getEmitter(Model* model, Behaviour* behaviour, EmitParams& params) {
    if (model == NULL || behaviour == NULL) {
        return NULL;
    }
    int8_t from = params.getEmit();
    if (behaviour->emitFromConnection()) {
        uint8_t emitGroups = params.emitGroups;
        uint8_t connCount = object.countConnections(emitGroups);
        if (connCount == 0) {
            LG_LOGF("emit failed, no connections for groups %d\n", emitGroups);
            return NULL;
        }
        from = from >= 0 ? from : static_cast<int8_t>(LG_RANDOM(connCount));
        return object.getConnection(from % connCount, emitGroups);
    }
    else {
        uint8_t emitGroups = params.getEmitGroups(model->emitGroups);
        uint8_t interCount = object.countEmittableIntersections(emitGroups);
        if (interCount == 0) {
            LG_LOGF("emit failed, no intersections for groups %d\n", emitGroups);
            return NULL;
        }
        from = from >= 0 ? from : static_cast<int8_t>(LG_RANDOM(interCount));
        return object.getEmittableIntersection(from % interCount, emitGroups);
    }
}

void State::activateList(Owner* from, LightList *lightList, uint8_t emitOffset, bool countTotals) {
    if (!ready() || lightList == NULL) {
        return;
    }
    lightList->bindRuntimeContext(object.runtimeContext());
    if (lightList->duration > 0) {
        // Rebase finite durations against the bound topology clock. Lists are
        // constructed before they have a runtime context, so without this they
        // inherit timestamps from the default global context and can expire
        // immediately on long-running devices.
        lightList->setDuration(lightList->duration);
    }
    lightList->emitOffset = emitOffset;
    lightList->numEmitted = 0;
    lightList->numSplits = 0;
    lightList->initEmit(emitOffset);
    lightList->emitter = from;
    if (countTotals) {
        totalLights += lightList->numLights;
        totalLightLists++;
    }
}

void State::doEmit(Owner* from, LightList *lightList, uint8_t emitOffset) {
    activateList(from, lightList, emitOffset, true);
}

void State::doEmit(Owner* from, LightList *lightList, EmitParams& params) {
    doEmit(from, lightList, params.emitOffset);
}

void State::update() {
  if (!ready()) return;
  BgLight* background = lightLists[0] != nullptr ? lightLists[0]->asBgLight() : nullptr;
  // Drawing is optional; retry its initialization once before rendering any pixels.
  drawingRuntime_.synchronize(object, background);
  if (background != nullptr && drawingRuntime_.mode() == lightgraph::drawing::DrawingMode::Drawing) {
    drawingRuntime_.refreshGeometry();
  }
  lightgraphAdvanceFrameTiming(object.runtimeContext(), object.nowMillis());
  const uint8_t substeps = lightgraphSimulationSubsteps(object.runtimeContext());
  for (uint8_t step = 0; step < substeps; step++) {
    lightgraphSetSimulationSubstep(object.runtimeContext(), substeps);
    updatePass(step + 1 == substeps);
  }
}

void State::updatePass(bool renderStep) {
  if (renderStep) {
    std::fill(pixelValuesR.begin(), pixelValuesR.end(), 0);
    std::fill(pixelValuesG.begin(), pixelValuesG.end(), 0);
    std::fill(pixelValuesB.begin(), pixelValuesB.end(), 0);
    std::fill(pixelDiv.begin(), pixelDiv.end(), 0);
    std::fill(geometricOccupancy.begin(), geometricOccupancy.end(), 0);
  }

  for (uint8_t i=0; i<MAX_LIGHT_LISTS; i++) {
    LightList* lightList = lightLists[i];
    if (lightList == NULL) continue;

    bool allExpired = lightList->update();
    if (allExpired) {
      // Keep slot 0 allocated for background, but make it non-visible once expired.
          if (i == 0) {
              lightList->visible = false;
              continue;
          }
          clearListSlot(i);
        }
        else if (lightList->visible) {
      BgLight* editableBackground = lightList->asBgLight();
      if (i == 0 && editableBackground != nullptr &&
          drawingRuntime_.mode() == lightgraph::drawing::DrawingMode::Drawing &&
          drawingRuntime_.placement() == lightgraph::drawing::DrawingPlacement::Overlay) {
        continue;
      }
#if LIGHTGRAPH_FRACTIONAL_RENDERING
      if (renderStep) {
        beginListRender(lightList);
      }
#endif
      // Check if the lightList is a BgLight
      if (lightList->editable && lightList->numLights == 0) {
        if (renderStep) {
          for (uint16_t p = 0; p < object.pixelCount; p++) {
              ColorRGB color = i == 0 && editableBackground != nullptr &&
                  drawingRuntime_.mode() == lightgraph::drawing::DrawingMode::Drawing
                  ? drawingRuntime_.layerColor(p) : lightList->getColor(p);
              setPixel(p, color, lightList);
          }
        }
      }
      else {
        // Normal light list processing
        for (uint16_t j=0; j<lightList->numLights; j++) {
            RuntimeLight* light = lightList->lights[j];
            if (light == NULL) continue;
            if (renderStep) {
              updateLight(light, j);
            } else {
              light->nextFrame();
            }
        }
      }
#if LIGHTGRAPH_FRACTIONAL_RENDERING
      if (renderStep) {
        endListRender(lightList);
      }
#endif
    }
  }
  if (renderStep) {
    renderDrawingOverlay();
  }
}

void State::updateLight(RuntimeLight* light, uint16_t listSlot) {
    if (!ready() || light == nullptr) return;
    const uint8_t centeredCoverage = light->list->centeredCoverage(listSlot);
    if (centeredCoverage == 0) {
        light->nextFrame();
        return;
    }
    // todo: perhaps it's OK to always retrieve pixels
    if (light->list->behaviour != NULL && (light->list->behaviour->renderSegment() || light->list->behaviour->fillEase())) {
      const bool randomColor = light->list->behaviour->randomColor();
      const uint16_t numPixels = light->writePixels(renderPixelScratch.data(), renderPixelScratch.size());
      ColorRGB color;
      for (uint16_t k = 1; k <= numPixels; ++k) {
        const uint16_t pixel = renderPixelScratch[k];
        if (k == 1 || randomColor) {
          color = light->getPixelColorAt(pixel).dim(centeredCoverage);
        }
        setPixels(pixel, color, light->list);
      }
    }
    else if (light->pixel1 >= 0) {
#if LIGHTGRAPH_FRACTIONAL_RENDERING
      setPixelsWeighted(
          static_cast<uint16_t>(light->pixel1),
          light->getPixelColorAt(light->pixel1),
          light->list,
          static_cast<uint8_t>((static_cast<uint16_t>(light->getPrimaryPixelWeight()) *
                                centeredCoverage + 127u) / 255u));
      if (light->hasSecondaryPixel()) {
        setPixelsWeighted(
            static_cast<uint16_t>(light->pixel2),
            light->getPixelColorAt(light->pixel2),
            light->list,
            static_cast<uint8_t>((static_cast<uint16_t>(light->pixel2Weight) *
                                  centeredCoverage + 127u) / 255u));
      }
#else
      ColorRGB color = light->getPixelColor().dim(centeredCoverage);
      setPixels(static_cast<uint16_t>(light->pixel1), color, light->list);
#endif
    }
    light->nextFrame();
}

bool State::setListLengths(const lightgraph::ListLengthUpdate* updates, size_t count) {
    if (!ready()) return false;
    if (count > 19 || (count > 0 && updates == nullptr)) {
        return false;
    }
    for (size_t i = 0; i < count; ++i) {
        const auto& update = updates[i];
        if (update.note_id == 0 || !std::isfinite(update.visible_length) ||
            update.visible_length < 0.0f) {
            return false;
        }
        for (size_t j = 0; j < i; ++j) {
            if (updates[j].note_id == update.note_id) {
                return false;
            }
        }
        const int8_t index = findList(update.note_id);
        if (index < 0) {
            continue;
        }
        const LightList* list = lightLists[index];
        if (expiredForLengthControl(list)) {
            continue;
        }
        if (list == nullptr || list->lengthMode != lightgraph::LengthMode::Centered ||
            update.visible_length > static_cast<float>(list->numLights)) {
            return false;
        }
    }
    for (size_t i = 0; i < count; ++i) {
        const int8_t index = findList(updates[i].note_id);
        if (index >= 0 && !expiredForLengthControl(lightLists[index])) {
            lightLists[index]->setVisibleLength(updates[i].visible_length);
        }
    }
    return true;
}

ColorRGB State::getPixel(uint16_t i, uint8_t maxBrightness) {
  ColorRGB color = ColorRGB(0, 0, 0);
  if (!ready() || i >= pixelDiv.size()) {
    return color;
  }
  const uint8_t div = pixelDiv[i];
  if (div != 0) {
    const uint16_t avgR = static_cast<uint16_t>(pixelValuesR[i] / div);
    const uint16_t avgG = static_cast<uint16_t>(pixelValuesG[i] / div);
    const uint16_t avgB = static_cast<uint16_t>(pixelValuesB[i] / div);

    const uint16_t clampedR = avgR > 255 ? 255 : avgR;
    const uint16_t clampedG = avgG > 255 ? 255 : avgG;
    const uint16_t clampedB = avgB > 255 ? 255 : avgB;

    color.R = static_cast<uint8_t>((clampedR * maxBrightness + 127u) / 255u);
    color.G = static_cast<uint8_t>((clampedG * maxBrightness + 127u) / 255u);
    color.B = static_cast<uint8_t>((clampedB * maxBrightness + 127u) / 255u);
  }
  return color;
}

void State::setPixelsWeighted(uint16_t pixel,
                              const ColorRGB& color,
                              const LightList* const lightList,
                              uint8_t weight) {
    if (weight == 0) {
        return;
    }
    markOccupancy(pixel, lightList);
    if (weight == FULL_BRIGHTNESS) {
        ColorRGB fullColor = color;
        setPixels(pixel, fullColor, lightList);
        return;
    }

    ColorRGB weightedColor = scaleColorByWeight(color, weight);
    if (weightedColor.R == 0 && weightedColor.G == 0 && weightedColor.B == 0) {
        return;
    }
    setPixels(pixel, weightedColor, lightList);
}

void State::setPixels(uint16_t pixel, ColorRGB &color, const LightList* const lightList) {
#if LIGHTGRAPH_FRACTIONAL_RENDERING
    if (renderingList != nullptr) {
        setListPixels(pixel, color, lightList);
        return;
    }
#endif
    setFramePixels(pixel, color, lightList);
}

void State::setFramePixels(uint16_t pixel, ColorRGB &color, const LightList* const lightList) {
    markOccupancy(pixel, lightList);
    setFramePixel(pixel, color, lightList);
    if (lightList != NULL && lightList->behaviour != NULL &&
        (lightList->behaviour->mirrorFlip() || lightList->behaviour->mirrorRotate())) {
        uint16_t* mirrorPixels = object.getMirroredPixels(pixel, lightList->behaviour->mirrorFlip() ? lightList->emitter : 0, lightList->behaviour->mirrorRotate());
        if (mirrorPixels != NULL) {
            // first value is length
            uint16_t numPixels = mirrorPixels[0];
            for (uint16_t k=1; k<numPixels+1; k++) {
                setFramePixel(mirrorPixels[k], color, lightList);
            }
        }
    }
}

#if LIGHTGRAPH_FRACTIONAL_RENDERING
void State::beginListRender(const LightList* lightList) {
    renderingList = lightList;
}

void State::endListRender(const LightList* lightList) {
    renderingList = nullptr;
    for (uint16_t pixel : listTouchedPixels) {
        const uint16_t red = listPixelValuesR[pixel];
        const uint16_t green = listPixelValuesG[pixel];
        const uint16_t blue = listPixelValuesB[pixel];
        if (red != 0 || green != 0 || blue != 0) {
            ColorRGB color(
                static_cast<uint8_t>(std::min<uint16_t>(red, FULL_BRIGHTNESS)),
                static_cast<uint8_t>(std::min<uint16_t>(green, FULL_BRIGHTNESS)),
                static_cast<uint8_t>(std::min<uint16_t>(blue, FULL_BRIGHTNESS)));
            setFramePixel(pixel, color, lightList);
        }
        listPixelValuesR[pixel] = 0;
        listPixelValuesG[pixel] = 0;
        listPixelValuesB[pixel] = 0;
    }
    listTouchedPixels.clear();
}

void State::setListPixels(uint16_t pixel, ColorRGB &color, const LightList* const lightList) {
    markOccupancy(pixel, lightList);
    setListPixel(pixel, color);
    if (lightList != NULL && lightList->behaviour != NULL &&
        (lightList->behaviour->mirrorFlip() || lightList->behaviour->mirrorRotate())) {
        uint16_t* mirrorPixels = object.getMirroredPixels(pixel, lightList->behaviour->mirrorFlip() ? lightList->emitter : 0, lightList->behaviour->mirrorRotate());
        if (mirrorPixels != NULL) {
            // first value is length
            uint16_t numPixels = mirrorPixels[0];
            for (uint16_t k=1; k<numPixels+1; k++) {
                setListPixel(mirrorPixels[k], color);
            }
        }
    }
}

void State::setListPixel(uint16_t pixel, ColorRGB &color) {
    if (pixel >= listPixelValuesR.size()) {
        return;
    }
    if (color.R == 0 && color.G == 0 && color.B == 0) {
        return;
    }

    if (listPixelValuesR[pixel] == 0 && listPixelValuesG[pixel] == 0 && listPixelValuesB[pixel] == 0) {
        listTouchedPixels.push_back(pixel);
    }

    listPixelValuesR[pixel] = static_cast<uint8_t>(std::min<uint16_t>(
        FULL_BRIGHTNESS,
        static_cast<uint16_t>(listPixelValuesR[pixel] + color.R)));
    listPixelValuesG[pixel] = static_cast<uint8_t>(std::min<uint16_t>(
        FULL_BRIGHTNESS,
        static_cast<uint16_t>(listPixelValuesG[pixel] + color.G)));
    listPixelValuesB[pixel] = static_cast<uint8_t>(std::min<uint16_t>(
        FULL_BRIGHTNESS,
        static_cast<uint16_t>(listPixelValuesB[pixel] + color.B)));
}
#endif

void State::setPixel(uint16_t pixel, ColorRGB &color, const LightList* const lightList) {
    markOccupancy(pixel, lightList);
#if LIGHTGRAPH_FRACTIONAL_RENDERING
    if (renderingList != nullptr) {
        setListPixel(pixel, color);
        return;
    }
#endif
    setFramePixel(pixel, color, lightList);
}

void State::setFramePixel(uint16_t pixel, ColorRGB &color, const LightList* const lightList) {
    if (pixel >= pixelValuesR.size()) {
        return;
    }

    // Apply blend mode based on the light list's setting
    BlendMode mode = lightList ? lightList->blendMode : BLEND_NORMAL;

    // Variables for current color components
    float r = 0.0f, g = 0.0f, b = 0.0f;
    // Normalize the new color to 0-1 range
    float newR = color.R / 255.0f;
    float newG = color.G / 255.0f;
    float newB = color.B / 255.0f;

    // Check most common basic blend modes first for efficiency
    if (mode == BLEND_NORMAL) {
        // Standard blend mode - add values and later divide by count
        pixelValuesR[pixel] += color.R;
        pixelValuesG[pixel] += color.G;
        pixelValuesB[pixel] += color.B;
        pixelDiv[pixel]++;
        return;
    } else if (mode == BLEND_REPLACE) {
        // Replace any existing color completely
        pixelValuesR[pixel] = color.R;
        pixelValuesG[pixel] = color.G;
        pixelValuesB[pixel] = color.B;
        pixelDiv[pixel] = 1;
        return;
    } else if (mode == BLEND_ADD) {
        // Direct addition without division later
        pixelValuesR[pixel] += color.R;
        pixelValuesG[pixel] += color.G;
        pixelValuesB[pixel] += color.B;
        return;
    }

    // For other blend modes, we need current color values
    if (pixelDiv[pixel] > 0) {
        r = (pixelValuesR[pixel] / (float)pixelDiv[pixel]) / 255.0f;
        g = (pixelValuesG[pixel] / (float)pixelDiv[pixel]) / 255.0f;
        b = (pixelValuesB[pixel] / (float)pixelDiv[pixel]) / 255.0f;
    } else {
        // No existing color, just use the new color for most blend modes
        pixelValuesR[pixel] = color.R;
        pixelValuesG[pixel] = color.G;
        pixelValuesB[pixel] = color.B;
        pixelDiv[pixel] = 1;
        return;
    }

    // Now handle the more complex blend modes
    switch (mode) {
        case BLEND_MULTIPLY:
            r *= newR;
            g *= newG;
            b *= newB;
            break;

        case BLEND_SCREEN:
            r = 1.0f - (1.0f - r) * (1.0f - newR);
            g = 1.0f - (1.0f - g) * (1.0f - newG);
            b = 1.0f - (1.0f - b) * (1.0f - newB);
            break;

        case BLEND_OVERLAY:
            r = (r < 0.5f) ? (2.0f * r * newR) : (1.0f - 2.0f * (1.0f - r) * (1.0f - newR));
            g = (g < 0.5f) ? (2.0f * g * newG) : (1.0f - 2.0f * (1.0f - g) * (1.0f - newG));
            b = (b < 0.5f) ? (2.0f * b * newB) : (1.0f - 2.0f * (1.0f - b) * (1.0f - newB));
            break;

        case BLEND_SUBTRACT:
            r = max(0.0f, r - newR);
            g = max(0.0f, g - newG);
            b = max(0.0f, b - newB);
            break;

        case BLEND_DIFFERENCE:
            r = std::abs(r - newR);
            g = std::abs(g - newG);
            b = std::abs(b - newB);
            break;

        case BLEND_EXCLUSION:
            r = r + newR - 2.0f * r * newR;
            g = g + newG - 2.0f * g * newG;
            b = b + newB - 2.0f * b * newB;
            break;

        case BLEND_DODGE:
            r = (newR == 1.0f) ? 1.0f : min(1.0f, r / (1.0f - newR));
            g = (newG == 1.0f) ? 1.0f : min(1.0f, g / (1.0f - newG));
            b = (newB == 1.0f) ? 1.0f : min(1.0f, b / (1.0f - newB));
            break;

        case BLEND_BURN:
            r = (newR == 0.0f) ? 0.0f : max(0.0f, 1.0f - (1.0f - r) / newR);
            g = (newG == 0.0f) ? 0.0f : max(0.0f, 1.0f - (1.0f - g) / newG);
            b = (newB == 0.0f) ? 0.0f : max(0.0f, 1.0f - (1.0f - b) / newB);
            break;

        case BLEND_HARD_LIGHT:
            r = (newR < 0.5f) ? (2.0f * newR * r) : (1.0f - 2.0f * (1.0f - newR) * (1.0f - r));
            g = (newG < 0.5f) ? (2.0f * newG * g) : (1.0f - 2.0f * (1.0f - newG) * (1.0f - g));
            b = (newB < 0.5f) ? (2.0f * newB * b) : (1.0f - 2.0f * (1.0f - newB) * (1.0f - b));
            break;

        case BLEND_SOFT_LIGHT:
            r = (newR < 0.5f) ? (r - (1.0f - 2.0f * newR) * r * (1.0f - r)) : (r + (2.0f * newR - 1.0f) * (sqrt(r) - r));
            g = (newG < 0.5f) ? (g - (1.0f - 2.0f * newG) * g * (1.0f - g)) : (g + (2.0f * newG - 1.0f) * (sqrt(g) - g));
            b = (newB < 0.5f) ? (b - (1.0f - 2.0f * newB) * b * (1.0f - b)) : (b + (2.0f * newB - 1.0f) * (sqrt(b) - b));
            break;

        case BLEND_LINEAR_LIGHT:
            r = (newR < 0.5f) ? max(0.0f, r + 2.0f * newR - 1.0f) : min(1.0f, r + 2.0f * (newR - 0.5f));
            g = (newG < 0.5f) ? max(0.0f, g + 2.0f * newG - 1.0f) : min(1.0f, g + 2.0f * (newG - 0.5f));
            b = (newB < 0.5f) ? max(0.0f, b + 2.0f * newB - 1.0f) : min(1.0f, b + 2.0f * (newB - 0.5f));
            break;

        case BLEND_VIVID_LIGHT:
            r = (newR < 0.5f) ? (newR == 0.0f ? 0.0f : max(0.0f, 1.0f - (1.0f - r) / (2.0f * newR))) :
                               (newR == 1.0f ? 1.0f : min(1.0f, r / (2.0f * (1.0f - newR))));
            g = (newG < 0.5f) ? (newG == 0.0f ? 0.0f : max(0.0f, 1.0f - (1.0f - g) / (2.0f * newG))) :
                               (newG == 1.0f ? 1.0f : min(1.0f, g / (2.0f * (1.0f - newG))));
            b = (newB < 0.5f) ? (newB == 0.0f ? 0.0f : max(0.0f, 1.0f - (1.0f - b) / (2.0f * newB))) :
                               (newB == 1.0f ? 1.0f : min(1.0f, b / (2.0f * (1.0f - newB))));
            break;

        case BLEND_PIN_LIGHT:
            r = (newR < 0.5f) ? min(r, 2.0f * newR) : max(r, 2.0f * (newR - 0.5f));
            g = (newG < 0.5f) ? min(g, 2.0f * newG) : max(g, 2.0f * (newG - 0.5f));
            b = (newB < 0.5f) ? min(b, 2.0f * newB) : max(b, 2.0f * (newB - 0.5f));
            break;

        default:
            // Fallback to normal blend for any unrecognized modes
            pixelValuesR[pixel] += color.R;
            pixelValuesG[pixel] += color.G;
            pixelValuesB[pixel] += color.B;
            pixelDiv[pixel]++;
            return;
    }

    // Set the calculated color values
    pixelValuesR[pixel] = static_cast<uint16_t>(r * 255.0f * pixelDiv[pixel]);
    pixelValuesG[pixel] = static_cast<uint16_t>(g * 255.0f * pixelDiv[pixel]);
    pixelValuesB[pixel] = static_cast<uint16_t>(b * 255.0f * pixelDiv[pixel]);
}

void State::markOccupancy(uint16_t pixel, const LightList* lightList) {
    if (lightList == nullptr || lightList == lightLists[0] || pixel >= object.pixelCount) {
        return;
    }
    geometricOccupancy[pixel >> 3u] |= static_cast<uint8_t>(1u << (pixel & 7u));
    if (lightList->behaviour != nullptr &&
        (lightList->behaviour->mirrorFlip() || lightList->behaviour->mirrorRotate())) {
        uint16_t* mirrors = object.getMirroredPixels(
            pixel,
            lightList->behaviour->mirrorFlip() ? lightList->emitter : nullptr,
            lightList->behaviour->mirrorRotate());
        if (mirrors != nullptr) {
            for (uint16_t i = 1; i <= mirrors[0]; ++i) {
                const uint16_t mirror = mirrors[i];
                if (mirror < object.pixelCount) {
                    geometricOccupancy[mirror >> 3u] |=
                        static_cast<uint8_t>(1u << (mirror & 7u));
                }
            }
        }
    }
}

bool State::isOccupied(uint16_t pixel) const {
    return pixel < object.pixelCount &&
           (geometricOccupancy[pixel >> 3u] & static_cast<uint8_t>(1u << (pixel & 7u))) != 0;
}

void State::renderDrawingOverlay() {
    BgLight* background = lightLists[0] != nullptr ? lightLists[0]->asBgLight() : nullptr;
    if (background == nullptr || !background->visible ||
        drawingRuntime_.mode() != lightgraph::drawing::DrawingMode::Drawing ||
        drawingRuntime_.placement() != lightgraph::drawing::DrawingPlacement::Overlay) {
        return;
    }
    for (uint16_t pixel = 0; pixel < object.pixelCount; ++pixel) {
        const bool occupied = isOccupied(pixel);
        if (drawingRuntime_.clipToContent() && !occupied) {
            continue;
        }
        if (occupied || pixelDiv[pixel] != 0 || pixelValuesR[pixel] != 0 ||
            pixelValuesG[pixel] != 0 || pixelValuesB[pixel] != 0) {
            const uint16_t divisor = pixelDiv[pixel] != 0 ? pixelDiv[pixel] : 1;
            pixelValuesR[pixel] = std::min<uint16_t>(
                FULL_BRIGHTNESS, static_cast<uint16_t>(pixelValuesR[pixel] / divisor));
            pixelValuesG[pixel] = std::min<uint16_t>(
                FULL_BRIGHTNESS, static_cast<uint16_t>(pixelValuesG[pixel] / divisor));
            pixelValuesB[pixel] = std::min<uint16_t>(
                FULL_BRIGHTNESS, static_cast<uint16_t>(pixelValuesB[pixel] / divisor));
            pixelDiv[pixel] = 1;
        }
        ColorRGB color = drawingRuntime_.layerColor(pixel);
        setFramePixel(pixel, color, background);
    }
}

void State::setupBg(uint8_t i) {
    setupBgChecked(i);
}

bool State::setupBgChecked(uint8_t i) {
    if (!ready() || i >= MAX_LIGHT_LISTS) {
        return false;
    }
    return constructBackground(i);
}

bool State::constructBackground(uint8_t i) {
    std::unique_ptr<BgLight> bgLight(new (std::nothrow) BgLight());
    if (bgLight == nullptr) {
        LG_LOGLN("setupBg failed: OOM creating background layer");
        lightgraphReportAllocationFailure(
            object.runtimeContext(),
            LightgraphAllocationFailureSite::SetupBgAllocation,
            static_cast<uint16_t>(i),
            0);
        return false;
    }
    bgLight->bindRuntimeContext(object.runtimeContext());
    // Configure the BgLight
    bgLight->model = object.getModel(0); // Use first model
    bgLight->setDuration(INFINITE_DURATION);

    bgLight->setup(object.pixelCount);

    // Use the palette directly, colorRule is now managed by the Palette
    bgLight->setPalette(Palette({0xFF0000}, {0.0f}));
    if (lightLists[i] != nullptr) {
        return replaceListSlot(i, bgLight.release());
    }
    lightLists[i] = bgLight.release();
    totalLightLists++;
    return true;
}

bool State::hasRequiredFrameBuffers() const {
    const size_t pixels = object.pixelCount;
    if (pixelValuesR.size() != pixels || pixelValuesG.size() != pixels ||
        pixelValuesB.size() != pixels || pixelDiv.size() != pixels ||
        geometricOccupancy.size() != (pixels + 7u) / 8u ||
        renderPixelScratch.size() < pixels + 3u || lightLists[0] == nullptr) {
        return false;
    }
#if LIGHTGRAPH_FRACTIONAL_RENDERING
    if (listPixelValuesR.size() != pixels || listPixelValuesG.size() != pixels ||
        listPixelValuesB.size() != pixels || listTouchedPixels.capacity() < pixels) {
        return false;
    }
#endif
    return true;
}

void State::setReservedTailSlots(uint8_t slots) {
    if (!ready()) return;
    reservedTailSlots = clampReservedTailSlots(slots);
}

uint8_t State::getReservedTailSlots() const {
    return reservedTailSlots;
}

uint8_t State::getLocalSlotEndExclusive() const {
    const uint8_t slotsToReserve = clampReservedTailSlots(reservedTailSlots);
    return static_cast<uint8_t>(MAX_LIGHT_LISTS - slotsToReserve);
}

bool State::clearListSlot(uint8_t slot) {
    if (!ready()) return false;
    if (slot >= MAX_LIGHT_LISTS) {
        return false;
    }

    LightList* existing = lightLists[slot];
    if (existing == nullptr) {
        return true;
    }

    if (slot == 0) {
        if (drawing().setVisible(false) == lightgraph::drawing::DrawingResult::Busy) {
            existing->visible = false;
        }
        return true;
    }

    if (totalLights >= existing->numLights) {
        totalLights = static_cast<uint16_t>(totalLights - existing->numLights);
    } else {
        totalLights = 0;
    }

    if (totalLightLists > 0) {
        totalLightLists--;
    }

    delete existing;
    lightLists[slot] = nullptr;
    return true;
}

bool State::replaceListSlot(uint8_t slot, LightList* replacement) {
    if (!ready()) {
        delete replacement;
        return false;
    }
    if (slot >= MAX_LIGHT_LISTS) {
        delete replacement;
        return false;
    }

    if (slot == 0 && replacement == nullptr) {
        if (lightLists[0] != nullptr) {
            if (drawing().setVisible(false) == lightgraph::drawing::DrawingResult::Busy) {
                lightLists[0]->visible = false;
            }
        }
        return true;
    }

    if (slot == 0 && lightLists[0] != nullptr) {
        drawingRuntime_.shutdown();
        LightList* existing = lightLists[0];
        if (totalLights >= existing->numLights) {
            totalLights = static_cast<uint16_t>(totalLights - existing->numLights);
        } else {
            totalLights = 0;
        }
        if (totalLightLists > 0) {
            totalLightLists--;
        }
        delete existing;
        lightLists[0] = nullptr;
    } else if (slot != 0) {
        clearListSlot(slot);
    }

    if (replacement == nullptr) {
        return true;
    }

    replacement->bindRuntimeContext(object.runtimeContext());
    lightLists[slot] = replacement;
    totalLights = static_cast<uint16_t>(totalLights + replacement->numLights);
    if (totalLightLists < std::numeric_limits<uint8_t>::max()) {
        totalLightLists++;
    }
    return true;
}

void State::colorAll() {
    if (!ready()) return;
    ColorRGB color;
    color.setRandom();
    for (uint8_t i=0; i<MAX_LIGHT_LISTS; i++) {
        if (lightLists[i] == NULL) continue;
        Palette updatedPalette = lightLists[i]->getPalette();
        updatedPalette.setColors({color});
        lightLists[i]->setPalette(updatedPalette);
    }
}

void State::splitAll() {
    if (!ready()) return;
  for (uint8_t i=0; i<MAX_LIGHT_LISTS; i++) {
    if (lightLists[i] == NULL) continue;
    lightLists[i]->split();
  }
}

void State::stopAll() {
    if (!ready()) return;
  for (uint8_t i=0; i<MAX_LIGHT_LISTS; i++) {
    if (lightLists[i] == NULL) continue;
    lightLists[i]->setDuration(0);
  }
}

bool State::isOn() {
    if (!ready()) return false;
    for (uint8_t i = 0; i < MAX_LIGHT_LISTS; i++) {
        if (lightLists[i] != NULL && lightLists[i]->visible) {
            return true;
        }
    }
    return false;
}

void State::setOn(bool newState) {
    if (!ready()) return;
    if (lightLists[0]) {
        if (drawing().setVisible(newState) == lightgraph::drawing::DrawingResult::Busy) {
            lightLists[0]->visible = newState;
        }
    }
    if (!newState) {
        autoEnabled = false;
    }
}

int8_t State::findList(uint16_t noteId) const {
    for (uint8_t i=0; i<MAX_LIGHT_LISTS; i++) {
      if (lightLists[i] == NULL) continue;
      if (lightLists[i]->noteId == noteId) {
        return i;
      }
    }
    return -1;
}

LightList* State::findListById(uint16_t id) {
  for (uint8_t i = 0; i < MAX_LIGHT_LISTS; i++) {
    if (lightLists[i] != NULL && lightLists[i]->id == id) {
      return lightLists[i];
    }
  }
  return nullptr;
}

void State::stopNote(uint16_t noteId) {
    if (!ready()) return;
    int8_t index = findList(noteId);
    if (index > -1) {
        lightLists[index]->setDuration(0);
    }
}

void State::debug() {
  for (uint8_t i=0; i<MAX_LIGHT_LISTS; i++) {
    if (lightLists[i] == NULL) continue;
    LG_STRING lights = "";
    for (uint16_t j=0; j<lightLists[i]->numLights; j++) {
      if (lightLists[i]->lights[j] == NULL || lightLists[i]->lights[j]->isExpired) {
        continue;
      }
      else {
        char label[32];
        std::snprintf(label, sizeof(label), "%u(%d), ",
                      static_cast<unsigned>(j),
                      static_cast<int>(lightLists[i]->lights[j]->pixel1));
        lights += label;
      }
    }
    LG_LOGF("LightList %d (%d) active lights:", i, lightLists[i]->numLights);
    LG_LOG(lights);
    LG_LOGLN("");
  }
}
