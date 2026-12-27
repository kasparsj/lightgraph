#ifndef PACKAGES_LIGHTGRAPH_SRC_TOPOLOGY_TOPOLOGYJSONCODEC_H_
#define PACKAGES_LIGHTGRAPH_SRC_TOPOLOGY_TOPOLOGYJSONCODEC_H_

#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>
#include <cstring>

#include "TopologyObject.h"

inline bool parseTopologyBoundedLong(JsonVariantConst value, long minValue, long maxValue, long& out) {
  const bool isNumber =
      value.is<int>() || value.is<long>() || value.is<unsigned int>() || value.is<unsigned long>();
  if (!isNumber) {
    return false;
  }
  const long parsed = value.as<long>();
  if (parsed < minValue || parsed > maxValue) {
    return false;
  }
  out = parsed;
  return true;
}

inline bool parseTopologyMacAddress(const String& input, uint8_t out[6]) {
  String normalized = input;
  normalized.replace(":", "");
  normalized.replace("-", "");
  normalized.trim();
  if (normalized.length() != 12) {
    return false;
  }

  for (int i = 0; i < 6; i++) {
    const int idx = i * 2;
    const char c1 = normalized.charAt(idx);
    const char c2 = normalized.charAt(idx + 1);
    auto hexValue = [](char c) -> int {
      if (c >= '0' && c <= '9') return c - '0';
      if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
      if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
      return -1;
    };
    const int h1 = hexValue(c1);
    const int h2 = hexValue(c2);
    if (h1 < 0 || h2 < 0) {
      return false;
    }
    out[i] = static_cast<uint8_t>((h1 << 4) | h2);
  }
  return true;
}

inline size_t normalizeTopologySnapshotDuplicatePortIds(TopologySnapshot& snapshot) {
  bool usedIds[256] = {false};
  bool hasDuplicate = false;

  for (const TopologyPortSnapshot& port : snapshot.ports) {
    if (usedIds[port.id]) {
      hasDuplicate = true;
      break;
    }
    usedIds[port.id] = true;
  }

  if (!hasDuplicate) {
    return 0;
  }

  for (size_t i = 0; i < 256; i++) {
    usedIds[i] = false;
  }

  size_t normalizedCount = 0;
  for (TopologyPortSnapshot& port : snapshot.ports) {
    if (!usedIds[port.id]) {
      usedIds[port.id] = true;
      continue;
    }

    uint16_t replacementId = 0;
    while (replacementId < 256 && usedIds[replacementId]) {
      replacementId += 1;
    }
    if (replacementId >= 256) {
      break;
    }

    port.id = static_cast<uint8_t>(replacementId);
    usedIds[port.id] = true;
    normalizedCount += 1;
  }

  return normalizedCount;
}

struct TopologySnapshotParseOptions {
  bool allowLenientExternalPorts = false;
};

inline bool parseTopologySnapshotFromJson(JsonObjectConst root, TopologySnapshot& snapshot, String& error,
                                          const TopologySnapshotParseOptions& options = {}) {
  long schemaVersion = 0;
  if (!parseTopologyBoundedLong(root["schemaVersion"], 0, 255, schemaVersion)) {
    error = "Missing schemaVersion";
    return false;
  }
  if (schemaVersion != 3) {
    error = "Unsupported schemaVersion; expected 3";
    return false;
  }
  snapshot.schemaVersion = static_cast<uint8_t>(schemaVersion);

  long pixelCount = 0;
  if (!parseTopologyBoundedLong(root["pixelCount"], 1, 65535, pixelCount)) {
    error = "Invalid or missing pixelCount";
    return false;
  }
  snapshot.pixelCount = static_cast<uint16_t>(pixelCount);

  JsonArrayConst intersections = root["intersections"];
  if (intersections.isNull()) {
    error = "Missing intersections array";
    return false;
  }
  for (JsonObjectConst intersectionJson : intersections) {
    long id = 0;
    long numPorts = 0;
    long topPixel = 0;
    long group = 0;
    bool allowEndOfLife = true;
    bool allowEmit = true;
    if (!parseTopologyBoundedLong(intersectionJson["id"], 0, 255, id) ||
        !parseTopologyBoundedLong(intersectionJson["numPorts"], 2, 9, numPorts) ||
        !parseTopologyBoundedLong(intersectionJson["topPixel"], 0, 65535, topPixel) ||
        !parseTopologyBoundedLong(intersectionJson["group"], 1, 255, group)) {
      error = "Invalid intersection entry";
      return false;
    }
    long bottomPixel = -1;
    if (!intersectionJson["bottomPixel"].isNull()) {
      if (!parseTopologyBoundedLong(intersectionJson["bottomPixel"], -1, 32767, bottomPixel)) {
        error = "Invalid intersection bottomPixel";
        return false;
      }
    }
    if (intersectionJson.containsKey("allowEndOfLife")) {
      if (!intersectionJson["allowEndOfLife"].is<bool>()) {
        error = "Invalid intersection allowEndOfLife";
        return false;
      }
      allowEndOfLife = intersectionJson["allowEndOfLife"].as<bool>();
    }
    if (intersectionJson.containsKey("allowEmit")) {
      if (!intersectionJson["allowEmit"].is<bool>()) {
        error = "Invalid intersection allowEmit";
        return false;
      }
      allowEmit = intersectionJson["allowEmit"].as<bool>();
    }
    snapshot.intersections.push_back({
        static_cast<uint8_t>(id),
        static_cast<uint8_t>(numPorts),
        static_cast<uint16_t>(topPixel),
        static_cast<int16_t>(bottomPixel),
        static_cast<uint8_t>(group),
        allowEndOfLife,
        allowEmit,
    });
  }

  JsonArrayConst connections = root["connections"];
  if (connections.isNull()) {
    error = "Missing connections array";
    return false;
  }
  for (JsonObjectConst connectionJson : connections) {
    long fromIntersectionId = 0;
    long toIntersectionId = 0;
    long group = 0;
    long numLeds = 0;
    if (!parseTopologyBoundedLong(connectionJson["fromIntersectionId"], 0, 255, fromIntersectionId) ||
        !parseTopologyBoundedLong(connectionJson["toIntersectionId"], 0, 255, toIntersectionId) ||
        !parseTopologyBoundedLong(connectionJson["group"], 1, 255, group) ||
        !parseTopologyBoundedLong(connectionJson["numLeds"], 0, 65535, numLeds)) {
      error = "Invalid connection entry";
      return false;
    }
    snapshot.connections.push_back({
        static_cast<uint8_t>(fromIntersectionId),
        static_cast<uint8_t>(toIntersectionId),
        static_cast<uint8_t>(group),
        static_cast<uint16_t>(numLeds),
    });
  }

  JsonArrayConst ports = root["ports"];
  if (ports.isNull()) {
    error = "Missing ports array";
    return false;
  }
  for (JsonObjectConst portJson : ports) {
    long id = 0;
    long intersectionId = 0;
    long slotIndex = 0;
    long group = 0;
    if (!parseTopologyBoundedLong(portJson["id"], 0, 255, id) ||
        !parseTopologyBoundedLong(portJson["intersectionId"], 0, 255, intersectionId) ||
        !parseTopologyBoundedLong(portJson["slotIndex"], 0, 255, slotIndex) ||
        !parseTopologyBoundedLong(portJson["group"], 1, 255, group)) {
      error = "Invalid port entry";
      return false;
    }

    String type = String(portJson["type"] | "internal");
    type.toLowerCase();
    const TopologyPortType portType =
        (type == "external") ? TopologyPortType::External : TopologyPortType::Internal;
    bool direction = false;

    std::array<uint8_t, 6> deviceMac = {0, 0, 0, 0, 0, 0};
    long targetPortId = 0;
    long targetIntersectionId = TOPOLOGY_TARGET_INTERSECTION_UNSET;
    bool hasTargetPortId = false;
    if (portType == TopologyPortType::External) {
      String portRole = String(portJson["portRole"] | "");
      portRole.toLowerCase();
      if (portRole == "inbound" || portRole == "outbound") {
        direction = true;
      } else if (options.allowLenientExternalPorts) {
        direction = true;
      } else {
        error = "Invalid external port portRole";
        return false;
      }

      if (!portJson.containsKey("deviceMac") && !options.allowLenientExternalPorts) {
        error = "External port missing deviceMac";
        return false;
      }
      if (portJson.containsKey("deviceMac")) {
        uint8_t parsedMac[6] = {0};
        if (!parseTopologyMacAddress(String(portJson["deviceMac"].as<const char*>()), parsedMac)) {
          if (!options.allowLenientExternalPorts) {
            error = "Invalid external port deviceMac";
            return false;
          }
        } else {
          for (uint8_t i = 0; i < 6; i++) {
            deviceMac[i] = parsedMac[i];
          }
        }
      }
      if (!portJson["targetPortId"].isNull()) {
        if (!parseTopologyBoundedLong(portJson["targetPortId"], 0, 255, targetPortId)) {
          if (!options.allowLenientExternalPorts) {
            error = "Invalid external port targetPortId";
            return false;
          }
        } else {
          hasTargetPortId = true;
        }
      }
      if (!portJson["targetIntersectionId"].isNull() &&
          !parseTopologyBoundedLong(portJson["targetIntersectionId"], 0, 255, targetIntersectionId) &&
          !options.allowLenientExternalPorts) {
        error = "Invalid external port targetIntersectionId";
        return false;
      }

      const bool hasTargetIntersectionId = targetIntersectionId != TOPOLOGY_TARGET_INTERSECTION_UNSET;
      if (!options.allowLenientExternalPorts && !hasTargetPortId && !hasTargetIntersectionId) {
        error = "External port requires targetPortId or targetIntersectionId";
        return false;
      }

      if (!options.allowLenientExternalPorts) {
        for (const TopologyPortSnapshot& existingPort : snapshot.ports) {
          if (existingPort.type != TopologyPortType::External ||
              existingPort.direction != direction ||
              existingPort.group != static_cast<uint8_t>(group)) {
            continue;
          }
          if (hasTargetPortId) {
            if (!existingPort.hasTargetPortId || existingPort.targetPortId != static_cast<uint8_t>(targetPortId)) {
              continue;
            }
          } else if (existingPort.hasTargetPortId ||
                     existingPort.targetIntersectionId != static_cast<int16_t>(targetIntersectionId)) {
            continue;
          }

          bool sameDeviceMac = true;
          for (uint8_t i = 0; i < 6; i++) {
            if (existingPort.deviceMac[i] != deviceMac[i]) {
              sameDeviceMac = false;
              break;
            }
          }
          if (sameDeviceMac) {
            error = "Duplicate external port mapping";
            return false;
          }
        }
      }
    } else {
      String endpointRole = String(portJson["endpointRole"] | "");
      endpointRole.toLowerCase();
      if (endpointRole == "from") {
        direction = false;
      } else if (endpointRole == "to") {
        direction = true;
      } else {
        error = "Invalid internal port endpointRole";
        return false;
      }
    }

    snapshot.ports.push_back({
        static_cast<uint8_t>(id),
        static_cast<uint8_t>(intersectionId),
        static_cast<uint8_t>(slotIndex),
        portType,
        direction,
        static_cast<uint8_t>(group),
        deviceMac,
        static_cast<uint8_t>(targetPortId),
        static_cast<int16_t>(targetIntersectionId),
        hasTargetPortId,
    });
  }

  JsonArrayConst models = root["models"];
  if (!models.isNull()) {
    for (JsonObjectConst modelJson : models) {
      long id = 0;
      long defaultWeight = 0;
      long emitGroups = 0;
      long maxLength = 0;
      long routingStrategy = 0;
      if (!parseTopologyBoundedLong(modelJson["id"], 0, 255, id) ||
          !parseTopologyBoundedLong(modelJson["defaultWeight"], 0, 255, defaultWeight) ||
          !parseTopologyBoundedLong(modelJson["emitGroups"], 0, 255, emitGroups) ||
          !parseTopologyBoundedLong(modelJson["maxLength"], 0, 65535, maxLength)) {
        error = "Invalid model entry";
        return false;
      }
      if (!modelJson["routingStrategy"].isNull() &&
          !parseTopologyBoundedLong(modelJson["routingStrategy"], 0, 1, routingStrategy)) {
        error = "Invalid model routingStrategy";
        return false;
      }

      TopologyModelSnapshot modelSnapshot{
          static_cast<uint8_t>(id),
          static_cast<uint8_t>(defaultWeight),
          static_cast<uint8_t>(emitGroups),
          static_cast<uint16_t>(maxLength),
          static_cast<RoutingStrategy>(routingStrategy),
          {},
      };

      JsonArrayConst weights = modelJson["weights"];
      if (!weights.isNull()) {
        for (JsonObjectConst weightJson : weights) {
          long outgoingPortId = 0;
          long portDefaultWeight = 0;
          if (!parseTopologyBoundedLong(weightJson["outgoingPortId"], 0, 255, outgoingPortId) ||
              !parseTopologyBoundedLong(weightJson["defaultWeight"], 0, 255, portDefaultWeight)) {
            error = "Invalid model weight entry";
            return false;
          }
          TopologyPortWeightSnapshot weightSnapshot{
              static_cast<uint8_t>(outgoingPortId),
              static_cast<uint8_t>(portDefaultWeight),
              {},
          };

          JsonArrayConst conditionals = weightJson["conditionals"];
          if (!conditionals.isNull()) {
            for (JsonObjectConst conditionalJson : conditionals) {
              long incomingPortId = 0;
              long conditionalWeight = 0;
              if (!parseTopologyBoundedLong(conditionalJson["incomingPortId"], 0, 255, incomingPortId) ||
                  !parseTopologyBoundedLong(conditionalJson["weight"], 0, 255, conditionalWeight)) {
                error = "Invalid conditional model weight entry";
                return false;
              }
              weightSnapshot.conditionals.push_back({
                  static_cast<uint8_t>(incomingPortId),
                  static_cast<uint8_t>(conditionalWeight),
              });
            }
          }

          modelSnapshot.weights.push_back(weightSnapshot);
        }
      }

      snapshot.models.push_back(modelSnapshot);
    }
  }

  JsonArrayConst gaps = root["gaps"];
  if (!gaps.isNull()) {
    for (JsonObjectConst gapJson : gaps) {
      long fromPixel = 0;
      long toPixel = 0;
      if (!parseTopologyBoundedLong(gapJson["fromPixel"], 0, 65535, fromPixel) ||
          !parseTopologyBoundedLong(gapJson["toPixel"], 0, 65535, toPixel)) {
        error = "Invalid gap entry";
        return false;
      }
      snapshot.gaps.push_back({
          static_cast<uint16_t>(fromPixel),
          static_cast<uint16_t>(toPixel),
      });
    }
  }

  return true;
}

namespace topology_json_detail {

// Use the same encoding for measurement and output. A cached topology can
// retain the String allocation for its entire lifetime.
struct Writer {
  String* output = nullptr;
  size_t bytes = 0;

  bool append(const char* chunk) {
    if (output) return output->concat(chunk);
    bytes += std::strlen(chunk);
    return true;
  }

  template <typename T>
  bool number(T value) {
    const String encoded(value);
    if (!encoded.length()) return false;
    if (output) return output->concat(encoded);
    bytes += encoded.length();
    return true;
  }
};

inline bool writeSnapshot(const TopologySnapshot& snapshot, Writer& writer) {
#define TOPOLOGY_JSON_APPEND(value)                                \
  do {                                                             \
    if (!writer.append(value)) {                                   \
      return false;                                                \
    }                                                              \
  } while (false)
#define TOPOLOGY_JSON_APPEND_NUMBER(value)                         \
  do {                                                             \
    if (!writer.number(value)) {                                   \
      return false;                                                \
    }                                                              \
  } while (false)

  TOPOLOGY_JSON_APPEND("{\"schemaVersion\":");
  TOPOLOGY_JSON_APPEND_NUMBER(snapshot.schemaVersion);
  TOPOLOGY_JSON_APPEND(",\"pixelCount\":");
  TOPOLOGY_JSON_APPEND_NUMBER(snapshot.pixelCount);

  TOPOLOGY_JSON_APPEND(",\"intersections\":[");
  for (size_t i = 0; i < snapshot.intersections.size(); i++) {
    if (i > 0) TOPOLOGY_JSON_APPEND(",");
    const TopologyIntersectionSnapshot& intersection = snapshot.intersections[i];
    TOPOLOGY_JSON_APPEND("{\"id\":");
    TOPOLOGY_JSON_APPEND_NUMBER(intersection.id);
    TOPOLOGY_JSON_APPEND(",\"numPorts\":");
    TOPOLOGY_JSON_APPEND_NUMBER(intersection.numPorts);
    TOPOLOGY_JSON_APPEND(",\"topPixel\":");
    TOPOLOGY_JSON_APPEND_NUMBER(intersection.topPixel);
    TOPOLOGY_JSON_APPEND(",\"bottomPixel\":");
    TOPOLOGY_JSON_APPEND_NUMBER(intersection.bottomPixel);
    TOPOLOGY_JSON_APPEND(",\"group\":");
    TOPOLOGY_JSON_APPEND_NUMBER(intersection.group);
    TOPOLOGY_JSON_APPEND(",\"allowEndOfLife\":");
    TOPOLOGY_JSON_APPEND(intersection.allowEndOfLife ? "true" : "false");
    TOPOLOGY_JSON_APPEND(",\"allowEmit\":");
    TOPOLOGY_JSON_APPEND(intersection.allowEmit ? "true" : "false");
    TOPOLOGY_JSON_APPEND("}");
  }
  TOPOLOGY_JSON_APPEND("]");

  TOPOLOGY_JSON_APPEND(",\"connections\":[");
  for (size_t i = 0; i < snapshot.connections.size(); i++) {
    if (i > 0) TOPOLOGY_JSON_APPEND(",");
    const TopologyConnectionSnapshot& connection = snapshot.connections[i];
    TOPOLOGY_JSON_APPEND("{\"fromIntersectionId\":");
    TOPOLOGY_JSON_APPEND_NUMBER(connection.fromIntersectionId);
    TOPOLOGY_JSON_APPEND(",\"toIntersectionId\":");
    TOPOLOGY_JSON_APPEND_NUMBER(connection.toIntersectionId);
    TOPOLOGY_JSON_APPEND(",\"group\":");
    TOPOLOGY_JSON_APPEND_NUMBER(connection.group);
    TOPOLOGY_JSON_APPEND(",\"numLeds\":");
    TOPOLOGY_JSON_APPEND_NUMBER(connection.numLeds);
    TOPOLOGY_JSON_APPEND("}");
  }
  TOPOLOGY_JSON_APPEND("]");

  TOPOLOGY_JSON_APPEND(",\"models\":[");
  for (size_t i = 0; i < snapshot.models.size(); i++) {
    if (i > 0) TOPOLOGY_JSON_APPEND(",");
    const TopologyModelSnapshot& model = snapshot.models[i];
    TOPOLOGY_JSON_APPEND("{\"id\":");
    TOPOLOGY_JSON_APPEND_NUMBER(model.id);
    TOPOLOGY_JSON_APPEND(",\"defaultWeight\":");
    TOPOLOGY_JSON_APPEND_NUMBER(model.defaultWeight);
    TOPOLOGY_JSON_APPEND(",\"emitGroups\":");
    TOPOLOGY_JSON_APPEND_NUMBER(model.emitGroups);
    TOPOLOGY_JSON_APPEND(",\"maxLength\":");
    TOPOLOGY_JSON_APPEND_NUMBER(model.maxLength);
    TOPOLOGY_JSON_APPEND(",\"routingStrategy\":");
    TOPOLOGY_JSON_APPEND_NUMBER(static_cast<uint8_t>(model.routingStrategy));
    TOPOLOGY_JSON_APPEND(",\"weights\":[");

    for (size_t j = 0; j < model.weights.size(); j++) {
      if (j > 0) TOPOLOGY_JSON_APPEND(",");
      const TopologyPortWeightSnapshot& weight = model.weights[j];
      TOPOLOGY_JSON_APPEND("{\"outgoingPortId\":");
      TOPOLOGY_JSON_APPEND_NUMBER(weight.outgoingPortId);
      TOPOLOGY_JSON_APPEND(",\"defaultWeight\":");
      TOPOLOGY_JSON_APPEND_NUMBER(weight.defaultWeight);
      TOPOLOGY_JSON_APPEND(",\"conditionals\":[");

      for (size_t k = 0; k < weight.conditionals.size(); k++) {
        if (k > 0) TOPOLOGY_JSON_APPEND(",");
        const TopologyWeightConditionalSnapshot& conditional = weight.conditionals[k];
        TOPOLOGY_JSON_APPEND("{\"incomingPortId\":");
        TOPOLOGY_JSON_APPEND_NUMBER(conditional.incomingPortId);
        TOPOLOGY_JSON_APPEND(",\"weight\":");
        TOPOLOGY_JSON_APPEND_NUMBER(conditional.weight);
        TOPOLOGY_JSON_APPEND("}");
      }
      TOPOLOGY_JSON_APPEND("]}");
    }
    TOPOLOGY_JSON_APPEND("]}");
  }
  TOPOLOGY_JSON_APPEND("]");

  TOPOLOGY_JSON_APPEND(",\"ports\":[");
  for (size_t i = 0; i < snapshot.ports.size(); i++) {
    if (i > 0) TOPOLOGY_JSON_APPEND(",");
    const TopologyPortSnapshot& port = snapshot.ports[i];
    const bool isExternal = port.type == TopologyPortType::External;
    TOPOLOGY_JSON_APPEND("{\"id\":");
    TOPOLOGY_JSON_APPEND_NUMBER(port.id);
    TOPOLOGY_JSON_APPEND(",\"intersectionId\":");
    TOPOLOGY_JSON_APPEND_NUMBER(port.intersectionId);
    TOPOLOGY_JSON_APPEND(",\"slotIndex\":");
    TOPOLOGY_JSON_APPEND_NUMBER(port.slotIndex);
    TOPOLOGY_JSON_APPEND(",\"type\":\"");
    TOPOLOGY_JSON_APPEND(isExternal ? "external" : "internal");
    if (isExternal) {
      TOPOLOGY_JSON_APPEND("\",\"portRole\":\"");
      TOPOLOGY_JSON_APPEND(port.direction ? "outbound" : "inbound");
    } else {
      TOPOLOGY_JSON_APPEND("\",\"endpointRole\":\"");
      TOPOLOGY_JSON_APPEND(port.direction ? "to" : "from");
    }
    TOPOLOGY_JSON_APPEND("\"");
    TOPOLOGY_JSON_APPEND(",\"group\":");
    TOPOLOGY_JSON_APPEND_NUMBER(port.group);

    if (isExternal) {
      char macBuffer[18] = {0};
      snprintf(macBuffer,
               sizeof(macBuffer),
               "%02X:%02X:%02X:%02X:%02X:%02X",
               port.deviceMac[0],
               port.deviceMac[1],
               port.deviceMac[2],
               port.deviceMac[3],
               port.deviceMac[4],
               port.deviceMac[5]);
      TOPOLOGY_JSON_APPEND(",\"deviceMac\":\"");
      TOPOLOGY_JSON_APPEND(macBuffer);
      TOPOLOGY_JSON_APPEND("\"");
      if (port.hasTargetPortId) {
        TOPOLOGY_JSON_APPEND(",\"targetPortId\":");
        TOPOLOGY_JSON_APPEND_NUMBER(port.targetPortId);
      }
      if (port.targetIntersectionId != TOPOLOGY_TARGET_INTERSECTION_UNSET) {
        TOPOLOGY_JSON_APPEND(",\"targetIntersectionId\":");
        TOPOLOGY_JSON_APPEND_NUMBER(port.targetIntersectionId);
      }
    }
    TOPOLOGY_JSON_APPEND("}");
  }
  TOPOLOGY_JSON_APPEND("]");

  TOPOLOGY_JSON_APPEND(",\"gaps\":[");
  for (size_t i = 0; i < snapshot.gaps.size(); i++) {
    if (i > 0) TOPOLOGY_JSON_APPEND(",");
    const PixelGap& gap = snapshot.gaps[i];
    TOPOLOGY_JSON_APPEND("{\"fromPixel\":");
    TOPOLOGY_JSON_APPEND_NUMBER(gap.fromPixel);
    TOPOLOGY_JSON_APPEND(",\"toPixel\":");
    TOPOLOGY_JSON_APPEND_NUMBER(gap.toPixel);
    TOPOLOGY_JSON_APPEND("}");
  }
  TOPOLOGY_JSON_APPEND("]}");

#undef TOPOLOGY_JSON_APPEND_NUMBER
#undef TOPOLOGY_JSON_APPEND

  return true;
}

}  // namespace topology_json_detail

inline bool serializeTopologySnapshotToJson(const TopologySnapshot& snapshot, String& output) {
  output = "";
  topology_json_detail::Writer measure;
  if (!topology_json_detail::writeSnapshot(snapshot, measure) || !output.reserve(measure.bytes))
    return false;
  topology_json_detail::Writer writer{&output};
  if (!topology_json_detail::writeSnapshot(snapshot, writer) || output.length() != measure.bytes) {
    output = "";
    return false;
  }
  return true;
}

inline String serializeTopologySnapshotToJson(const TopologySnapshot& snapshot) {
  String output;
  if (!serializeTopologySnapshotToJson(snapshot, output)) {
    output = "";
  }
  return output;
}

#endif  // PACKAGES_LIGHTGRAPH_SRC_TOPOLOGY_TOPOLOGYJSONCODEC_H_
