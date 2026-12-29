// Copyright 2026 Andrew Ellem (WingedPixel)
// SPDX-License-Identifier: Apache-2.0
#include "glb_loader.h"
#include "../core/math.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include <wincodec.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace gtip {

namespace {

// ============================================================================
// 1. Minimal Zero-Dependency JSON Parser (RFC 8259 compliant for glTF 2.0)
// ============================================================================
struct JsonValue {
    enum class Type { Null, Bool, Number, String, Array, Object };
    Type type = Type::Null;
    bool boolVal = false;
    double numVal = 0.0;
    std::string strVal;
    std::vector<JsonValue> arrVal;
    std::unordered_map<std::string, JsonValue> objVal;

    bool isNull() const { return type == Type::Null; }
    bool isBool() const { return type == Type::Bool; }
    bool isNumber() const { return type == Type::Number; }
    bool isString() const { return type == Type::String; }
    bool isArray() const { return type == Type::Array; }
    bool isObject() const { return type == Type::Object; }

    const JsonValue* get(const std::string& key) const {
        if (type != Type::Object) return nullptr;
        auto it = objVal.find(key);
        return (it != objVal.end()) ? &it->second : nullptr;
    }

    int asInt(int def = 0) const { return isNumber() ? static_cast<int>(numVal) : def; }
    uint32_t asUInt(uint32_t def = 0) const {
        return (isNumber() && numVal >= 0.0) ? static_cast<uint32_t>(numVal) : def;
    }
    float asFloat(float def = 0.0f) const { return isNumber() ? static_cast<float>(numVal) : def; }
    bool asBool(bool def = false) const { return isBool() ? boolVal : def; }
    const std::string& asString() const {
        static const std::string kEmpty;
        return isString() ? strVal : kEmpty;
    }
};

class JsonParser {
public:
    JsonParser(const char* data, size_t len) : m_data(data), m_len(len), m_pos(0) {
        // Skip optional UTF-8 BOM
        if (m_len >= 3 &&
            static_cast<uint8_t>(m_data[0]) == 0xEF &&
            static_cast<uint8_t>(m_data[1]) == 0xBB &&
            static_cast<uint8_t>(m_data[2]) == 0xBF) {
            m_pos = 3;
        }
    }

    bool parse(JsonValue& out) {
        skipWs();
        if (!parseValue(out, 0)) return false;
        skipWs();
        return true;
    }

private:
    const char* m_data;
    size_t m_len;
    size_t m_pos;

    static constexpr int MAX_DEPTH = 96;

    void skipWs() {
        while (m_pos < m_len) {
            char c = m_data[m_pos];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\0') {
                ++m_pos;
            } else {
                break;
            }
        }
    }

    bool parseValue(JsonValue& out, int depth) {
        if (depth > MAX_DEPTH) return false;
        skipWs();
        if (m_pos >= m_len) return false;
        char c = m_data[m_pos];
        if (c == '{') return parseObject(out, depth + 1);
        if (c == '[') return parseArray(out, depth + 1);
        if (c == '"') {
            out.type = JsonValue::Type::String;
            return parseString(out.strVal);
        }
        if (c == 't') return parseLiteral("true", out, true);
        if (c == 'f') return parseLiteral("false", out, false);
        if (c == 'n') {
            if (m_pos + 4 <= m_len && std::memcmp(m_data + m_pos, "null", 4) == 0) {
                m_pos += 4;
                out.type = JsonValue::Type::Null;
                return true;
            }
            return false;
        }
        if (c == '-' || (c >= '0' && c <= '9')) return parseNumber(out);
        return false;
    }

    bool parseLiteral(const char* lit, JsonValue& out, bool val) {
        size_t n = std::strlen(lit);
        if (m_pos + n <= m_len && std::memcmp(m_data + m_pos, lit, n) == 0) {
            m_pos += n;
            out.type = JsonValue::Type::Bool;
            out.boolVal = val;
            return true;
        }
        return false;
    }

    bool parseString(std::string& out) {
        if (m_pos >= m_len || m_data[m_pos] != '"') return false;
        ++m_pos;
        out.clear();
        while (m_pos < m_len) {
            char c = m_data[m_pos++];
            if (c == '"') return true;
            if (c == '\\') {
                if (m_pos >= m_len) return false;
                char esc = m_data[m_pos++];
                switch (esc) {
                    case '"':  out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/':  out.push_back('/'); break;
                    case 'b':  out.push_back('\b'); break;
                    case 'f':  out.push_back('\f'); break;
                    case 'n':  out.push_back('\n'); break;
                    case 'r':  out.push_back('\r'); break;
                    case 't':  out.push_back('\t'); break;
                    case 'u': {
                        if (m_pos + 4 > m_len) return false;
                        unsigned int code = 0;
                        for (int k = 0; k < 4; ++k) {
                            char h = m_data[m_pos++];
                            code <<= 4;
                            if (h >= '0' && h <= '9') code |= static_cast<unsigned int>(h - '0');
                            else if (h >= 'a' && h <= 'f') code |= static_cast<unsigned int>(10 + h - 'a');
                            else if (h >= 'A' && h <= 'F') code |= static_cast<unsigned int>(10 + h - 'A');
                            else return false;
                        }
                        if (code < 0x80u) {
                            out.push_back(static_cast<char>(code));
                        } else if (code < 0x800u) {
                            out.push_back(static_cast<char>(0xC0u | (code >> 6)));
                            out.push_back(static_cast<char>(0x80u | (code & 0x3Fu)));
                        } else {
                            out.push_back(static_cast<char>(0xE0u | (code >> 12)));
                            out.push_back(static_cast<char>(0x80u | ((code >> 6) & 0x3Fu)));
                            out.push_back(static_cast<char>(0x80u | (code & 0x3Fu)));
                        }
                        break;
                    }
                    default:
                        out.push_back(esc);
                        break;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }

    bool parseNumber(JsonValue& out) {
        size_t start = m_pos;
        if (m_pos < m_len && m_data[m_pos] == '-') ++m_pos;
        if (m_pos >= m_len || !(m_data[m_pos] >= '0' && m_data[m_pos] <= '9')) return false;
        while (m_pos < m_len && m_data[m_pos] >= '0' && m_data[m_pos] <= '9') ++m_pos;
        if (m_pos < m_len && m_data[m_pos] == '.') {
            ++m_pos;
            while (m_pos < m_len && m_data[m_pos] >= '0' && m_data[m_pos] <= '9') ++m_pos;
        }
        if (m_pos < m_len && (m_data[m_pos] == 'e' || m_data[m_pos] == 'E')) {
            ++m_pos;
            if (m_pos < m_len && (m_data[m_pos] == '+' || m_data[m_pos] == '-')) ++m_pos;
            while (m_pos < m_len && m_data[m_pos] >= '0' && m_data[m_pos] <= '9') ++m_pos;
        }
        std::string tmp(m_data + start, m_pos - start);
        char* endPtr = nullptr;
        out.type = JsonValue::Type::Number;
        out.numVal = std::strtod(tmp.c_str(), &endPtr);
        return (endPtr && endPtr != tmp.c_str());
    }

    bool parseArray(JsonValue& out, int depth) {
        ++m_pos; // '['
        out.type = JsonValue::Type::Array;
        out.arrVal.clear();
        skipWs();
        if (m_pos < m_len && m_data[m_pos] == ']') {
            ++m_pos;
            return true;
        }
        while (m_pos < m_len) {
            JsonValue elem;
            if (!parseValue(elem, depth)) return false;
            out.arrVal.push_back(std::move(elem));
            skipWs();
            if (m_pos >= m_len) return false;
            if (m_data[m_pos] == ',') {
                ++m_pos;
            } else if (m_data[m_pos] == ']') {
                ++m_pos;
                return true;
            } else {
                return false;
            }
        }
        return false;
    }

    bool parseObject(JsonValue& out, int depth) {
        ++m_pos; // '{'
        out.type = JsonValue::Type::Object;
        out.objVal.clear();
        skipWs();
        if (m_pos < m_len && m_data[m_pos] == '}') {
            ++m_pos;
            return true;
        }
        while (m_pos < m_len) {
            skipWs();
            std::string key;
            if (!parseString(key)) return false;
            skipWs();
            if (m_pos >= m_len || m_data[m_pos] != ':') return false;
            ++m_pos;
            JsonValue val;
            if (!parseValue(val, depth)) return false;
            out.objVal.emplace(std::move(key), std::move(val));
            skipWs();
            if (m_pos >= m_len) return false;
            if (m_data[m_pos] == ',') {
                ++m_pos;
            } else if (m_data[m_pos] == '}') {
                ++m_pos;
                return true;
            } else {
                return false;
            }
        }
        return false;
    }
};

// ============================================================================
// 2. Base64 Decoder (for data:image/...;base64,... embedded URIs)
// ============================================================================
bool decodeBase64(const std::string& input, std::vector<uint8_t>& out) {
    static const auto kTable = []() {
        std::array<int8_t, 256> t;
        t.fill(-1);
        for (int i = 0; i < 26; ++i) t[size_t('A' + i)] = static_cast<int8_t>(i);
        for (int i = 0; i < 26; ++i) t[size_t('a' + i)] = static_cast<int8_t>(26 + i);
        for (int i = 0; i < 10; ++i) t[size_t('0' + i)] = static_cast<int8_t>(52 + i);
        t[size_t('+')] = 62;
        t[size_t('/')] = 63;
        return t;
    }();

    out.clear();
    out.reserve((input.size() * 3) / 4);
    uint32_t val = 0;
    int valb = -8;
    for (unsigned char c : input) {
        if (c == '=') break;
        int8_t d = kTable[c];
        if (d < 0) continue;
        val = (val << 6) | static_cast<uint32_t>(d);
        valb += 6;
        if (valb >= 0) {
            out.push_back(static_cast<uint8_t>((val >> valb) & 0xFFu));
            valb -= 8;
        }
    }
    return !out.empty();
}

// ============================================================================
// 3. Windows WIC Embedded Image Decoder (PNG / JPEG / BMP / WebP -> RGBA8)
// ============================================================================
bool decodeImageMemoryWIC(const uint8_t* encodedBytes, size_t byteLen,
                          uint32_t targetW, uint32_t targetH,
                          std::vector<uint8_t>& outRgba) {
    if (!encodedBytes || byteLen == 0 || targetW == 0 || targetH == 0) return false;

    HRESULT hrInit = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool needUninit = SUCCEEDED(hrInit);
    if (FAILED(hrInit) && hrInit != RPC_E_CHANGED_MODE) {
        return false;
    }

    bool ok = false;
    IWICImagingFactory* factory = nullptr;
    IWICStream* stream = nullptr;
    IWICBitmapDecoder* decoder = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICBitmapScaler* scaler = nullptr;
    IWICFormatConverter* converter = nullptr;

    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(&factory));
    if (SUCCEEDED(hr) && factory) {
        hr = factory->CreateStream(&stream);
    }
    if (SUCCEEDED(hr) && stream) {
        hr = stream->InitializeFromMemory(const_cast<BYTE*>(reinterpret_cast<const BYTE*>(encodedBytes)),
                                          static_cast<DWORD>(byteLen));
    }
    if (SUCCEEDED(hr) && stream) {
        hr = factory->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnDemand, &decoder);
    }
    if (SUCCEEDED(hr) && decoder) {
        hr = decoder->GetFrame(0, &frame);
    }

    IWICBitmapSource* source = frame;
    if (SUCCEEDED(hr) && frame) {
        UINT srcW = 0, srcH = 0;
        frame->GetSize(&srcW, &srcH);
        if (srcW != targetW || srcH != targetH) {
            hr = factory->CreateBitmapScaler(&scaler);
            if (SUCCEEDED(hr) && scaler) {
                hr = scaler->Initialize(frame, targetW, targetH, WICBitmapInterpolationModeHighQualityCubic);
                if (FAILED(hr)) {
                    hr = scaler->Initialize(frame, targetW, targetH, WICBitmapInterpolationModeFant);
                }
                if (SUCCEEDED(hr)) {
                    source = scaler;
                }
            }
        }
    }

    if (SUCCEEDED(hr) && source) {
        hr = factory->CreateFormatConverter(&converter);
    }
    if (SUCCEEDED(hr) && converter) {
        hr = converter->Initialize(source, GUID_WICPixelFormat32bppRGBA,
                                   WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom);
    }
    if (SUCCEEDED(hr) && converter) {
        const UINT stride = targetW * 4u;
        const UINT bufSize = stride * targetH;
        outRgba.resize(bufSize);
        hr = converter->CopyPixels(nullptr, stride, bufSize, outRgba.data());
        ok = SUCCEEDED(hr);
    }

    if (converter) converter->Release();
    if (scaler) scaler->Release();
    if (frame) frame->Release();
    if (decoder) decoder->Release();
    if (stream) stream->Release();
    if (factory) factory->Release();
    if (needUninit) CoUninitialize();
    return ok;
}

// ============================================================================
// 4. Math & Geometry Helpers for glTF 2.0
// ============================================================================
Mat4 mat4FromQuat(float x, float y, float z, float w) {
    float len = std::sqrt(x * x + y * y + z * z + w * w);
    if (len > 1e-7f) {
        float inv = 1.0f / len;
        x *= inv; y *= inv; z *= inv; w *= inv;
    } else {
        x = y = z = 0.0f; w = 1.0f;
    }
    const float xx = x * x, yy = y * y, zz = z * z;
    const float xy = x * y, xz = x * z, yz = y * z;
    const float wx = w * x, wy = w * y, wz = w * z;

    Mat4 r = Mat4::identity();
    // Column 0
    r.m[0] = 1.0f - 2.0f * (yy + zz);
    r.m[1] = 2.0f * (xy + wz);
    r.m[2] = 2.0f * (xz - wy);
    // Column 1
    r.m[4] = 2.0f * (xy - wz);
    r.m[5] = 1.0f - 2.0f * (xx + zz);
    r.m[6] = 2.0f * (yz + wx);
    // Column 2
    r.m[8]  = 2.0f * (xz + wy);
    r.m[9]  = 2.0f * (yz - wx);
    r.m[10] = 1.0f - 2.0f * (xx + yy);
    return r;
}

float det3x3(const Mat4& m) {
    return m.m[0] * (m.m[5] * m.m[10] - m.m[9] * m.m[6])
         - m.m[4] * (m.m[1] * m.m[10] - m.m[9] * m.m[2])
         + m.m[8] * (m.m[1] * m.m[6]  - m.m[5] * m.m[2]);
}

Vec3 transformNormal(const Mat4& invTranspose, const Vec3& n) {
    Vec3 out{
        invTranspose.m[0] * n.x + invTranspose.m[4] * n.y + invTranspose.m[8]  * n.z,
        invTranspose.m[1] * n.x + invTranspose.m[5] * n.y + invTranspose.m[9]  * n.z,
        invTranspose.m[2] * n.x + invTranspose.m[6] * n.y + invTranspose.m[10] * n.z
    };
    return normalize(out);
}

Vec3 transformDir(const Mat4& m, const Vec3& d) {
    return {
        m.m[0] * d.x + m.m[4] * d.y + m.m[8]  * d.z,
        m.m[1] * d.x + m.m[5] * d.y + m.m[9]  * d.z,
        m.m[2] * d.x + m.m[6] * d.y + m.m[10] * d.z
    };
}

Mat4 transposeMat4(const Mat4& a) {
    Mat4 r;
    for (int col = 0; col < 4; ++col) {
        for (int row = 0; row < 4; ++row) {
            r.at(col, row) = a.at(row, col);
        }
    }
    return r;
}

Vec4 makeOrthoTangent(const Vec3& n, const Vec3& hint, float handedness = 1.0f) {
    Vec3 t = hint - n * dot(hint, n);
    if (t.lengthSq() < 1e-6f) {
        Vec3 fallback = (std::abs(n.y) < 0.9f) ? Vec3{0.0f, 1.0f, 0.0f} : Vec3{1.0f, 0.0f, 0.0f};
        t = cross(fallback, n);
    }
    t = normalize(t);
    return Vec4{t.x, t.y, t.z, handedness >= 0.0f ? 1.0f : -1.0f};
}

// ============================================================================
// 5. glTF 2.0 Accessor Reader
// ============================================================================
struct GltfBufferView {
    size_t byteOffset = 0;
    size_t byteLength = 0;
    size_t byteStride = 0;
};

struct GltfAccessor {
    int bufferView = -1;
    size_t byteOffset = 0;
    uint32_t componentType = 0; // 5120=i8, 5121=u8, 5122=i16, 5123=u16, 5125=u32, 5126=f32
    uint32_t count = 0;
    uint32_t numComponents = 0; // 1=SCALAR, 2=VEC2, 3=VEC3, 4=VEC4
    bool normalized = false;
};

uint32_t componentByteSize(uint32_t compType) {
    switch (compType) {
        case 5120: case 5121: return 1;
        case 5122: case 5123: return 2;
        case 5125: case 5126: return 4;
        default: return 0;
    }
}

uint32_t accessorTypeComponents(const std::string& typeStr) {
    if (typeStr == "SCALAR") return 1;
    if (typeStr == "VEC2")   return 2;
    if (typeStr == "VEC3")   return 3;
    if (typeStr == "VEC4")   return 4;
    if (typeStr == "MAT2")   return 4;
    if (typeStr == "MAT3")   return 9;
    if (typeStr == "MAT4")   return 16;
    return 0;
}

float readComponentFloat(const uint8_t* ptr, uint32_t compType, bool normalized) {
    switch (compType) {
        case 5126: { // FLOAT
            float f = 0.0f;
            std::memcpy(&f, ptr, sizeof(float));
            return std::isfinite(f) ? f : 0.0f;
        }
        case 5121: { // UNSIGNED_BYTE
            uint8_t v = *ptr;
            return normalized ? (float(v) / 255.0f) : float(v);
        }
        case 5120: { // BYTE
            int8_t v = static_cast<int8_t>(*ptr);
            return normalized ? std::max(float(v) / 127.0f, -1.0f) : float(v);
        }
        case 5123: { // UNSIGNED_SHORT
            uint16_t v = 0;
            std::memcpy(&v, ptr, sizeof(uint16_t));
            return normalized ? (float(v) / 65535.0f) : float(v);
        }
        case 5122: { // SHORT
            int16_t v = 0;
            std::memcpy(&v, ptr, sizeof(int16_t));
            return normalized ? std::max(float(v) / 32767.0f, -1.0f) : float(v);
        }
        case 5125: { // UNSIGNED_INT
            uint32_t v = 0;
            std::memcpy(&v, ptr, sizeof(uint32_t));
            return float(v);
        }
        default:
            return 0.0f;
    }
}

uint32_t readComponentUInt(const uint8_t* ptr, uint32_t compType) {
    switch (compType) {
        case 5121: return static_cast<uint32_t>(*ptr);
        case 5123: {
            uint16_t v = 0;
            std::memcpy(&v, ptr, sizeof(uint16_t));
            return static_cast<uint32_t>(v);
        }
        case 5125: {
            uint32_t v = 0;
            std::memcpy(&v, ptr, sizeof(uint32_t));
            return v;
        }
        default: return 0;
    }
}

bool readAccessorFloats(const GltfAccessor& acc,
                        const std::vector<GltfBufferView>& views,
                        const std::vector<uint8_t>& binData,
                        uint32_t elemIndex,
                        float* outVals,
                        uint32_t maxComps) {
    if (acc.bufferView < 0 || static_cast<size_t>(acc.bufferView) >= views.size()) return false;
    if (elemIndex >= acc.count) return false;
    const auto& bv = views[static_cast<size_t>(acc.bufferView)];
    const uint32_t cSize = componentByteSize(acc.componentType);
    if (cSize == 0 || acc.numComponents == 0) return false;
    const size_t elemSize = size_t(cSize) * size_t(acc.numComponents);
    const size_t stride = (bv.byteStride != 0) ? bv.byteStride : elemSize;
    const size_t relOffset = acc.byteOffset + size_t(elemIndex) * stride;
    if (relOffset > bv.byteLength || elemSize > bv.byteLength - relOffset) return false;
    const size_t offset = bv.byteOffset + relOffset;
    if (offset > binData.size() || elemSize > binData.size() - offset) return false;

    const uint32_t n = std::min(acc.numComponents, maxComps);
    for (uint32_t c = 0; c < n; ++c) {
        outVals[c] = readComponentFloat(binData.data() + offset + size_t(c) * cSize,
                                        acc.componentType, acc.normalized);
    }
    return true;
}

bool readAccessorIndex(const GltfAccessor& acc,
                       const std::vector<GltfBufferView>& views,
                       const std::vector<uint8_t>& binData,
                       uint32_t elemIndex,
                       uint32_t& outIdx) {
    if (acc.bufferView < 0 || static_cast<size_t>(acc.bufferView) >= views.size()) return false;
    if (elemIndex >= acc.count) return false;
    const auto& bv = views[static_cast<size_t>(acc.bufferView)];
    const uint32_t cSize = componentByteSize(acc.componentType);
    if (cSize == 0) return false;
    const size_t elemSize = size_t(cSize);
    const size_t stride = (bv.byteStride != 0) ? bv.byteStride : elemSize;
    const size_t relOffset = acc.byteOffset + size_t(elemIndex) * stride;
    if (relOffset > bv.byteLength || elemSize > bv.byteLength - relOffset) return false;
    const size_t offset = bv.byteOffset + relOffset;
    if (offset > binData.size() || elemSize > binData.size() - offset) return false;
    outIdx = readComponentUInt(binData.data() + offset, acc.componentType);
    return true;
}

// ============================================================================
// 6. glTF Parsed Material & Image Metadata
// ============================================================================
struct GltfMaterial {
    std::string name;
    Vec4 baseColorFactor{1.0f, 1.0f, 1.0f, 1.0f};
    float roughnessFactor = 0.45f;
    float metallicFactor = 0.15f;
    float emissiveStrength = 0.0f;
    float clearcoatFactor = -1.0f; // <0 means auto-derive from roughness
    int baseColorTexIdx = -1;
    int metallicRoughnessTexIdx = -1;
    int normalTexIdx = -1;
    int occlusionTexIdx = -1;
    float normalScale = 1.0f;
    float occlusionStrength = 1.0f;
    bool doubleSided = false;
};

struct GltfImageSource {
    int bufferView = -1;
    std::string uri;
};

bool loadImageBytes(const GltfImageSource& img,
                    const std::vector<GltfBufferView>& views,
                    const std::vector<uint8_t>& binData,
                    const std::filesystem::path& glbDir,
                    std::vector<uint8_t>& outBytes) {
    outBytes.clear();
    if (img.bufferView >= 0 && static_cast<size_t>(img.bufferView) < views.size()) {
        const auto& bv = views[static_cast<size_t>(img.bufferView)];
        if (bv.byteOffset + bv.byteLength <= binData.size() && bv.byteLength > 0) {
            outBytes.assign(binData.begin() + static_cast<ptrdiff_t>(bv.byteOffset),
                            binData.begin() + static_cast<ptrdiff_t>(bv.byteOffset + bv.byteLength));
            return true;
        }
    }
    if (!img.uri.empty()) {
        // Check data URI: data:image/png;base64,...
        const size_t commaPos = img.uri.find("base64,");
        if (commaPos != std::string::npos) {
            return decodeBase64(img.uri.substr(commaPos + 7), outBytes);
        }
        // Fallback: relative external texture file next to the .glb
        std::filesystem::path fullPath = glbDir / img.uri;
        std::ifstream f(fullPath, std::ios::binary | std::ios::ate);
        if (f.is_open()) {
            const auto sz = f.tellg();
            if (sz > 0) {
                outBytes.resize(static_cast<size_t>(sz));
                f.seekg(0, std::ios::beg);
                f.read(reinterpret_cast<char*>(outBytes.data()), sz);
                return f.good();
            }
        }
    }
    return false;
}

// ============================================================================
// 7. Static Vehicle Override Registry & Asset Directory Discovery
// ============================================================================
struct VehicleSlotSpec {
    MeshID meshId;
    const char* filename;
    const char* displayName;
    float targetLength;
    float defaultYOffset;
    bool isBoat;
};

constexpr std::array<VehicleSlotSpec, 12> kVehicleSlots = {{
    {MeshID::SportsCarBody,    "sports_car.glb",   "Sports Car",     4.60f,  0.00f, false},
    {MeshID::SedanBody,        "sedan.glb",        "Sedan",          4.70f,  0.00f, false},
    {MeshID::MuscleCarBody,    "muscle_car.glb",   "Muscle Car",     4.80f,  0.00f, false},
    {MeshID::SUVBody,          "suv.glb",          "SUV",            4.85f,  0.00f, false},
    {MeshID::PickupTruckBody,  "pickup_truck.glb", "Pickup Truck",   5.50f,  0.00f, false},
    {MeshID::SemiBoxTruckBody, "box_truck.glb",    "Box Truck",      7.40f,  0.00f, false},
    {MeshID::PoliceCarBody,    "police_car.glb",   "Police Cruiser", 4.75f,  0.00f, false},
    {MeshID::AmbulanceBody,    "ambulance.glb",    "EMS Ambulance",  5.80f,  0.00f, false},
    {MeshID::SpeedBoatHull,    "speedboat.glb",    "Speedboat",      6.60f, -0.35f, true},
    {MeshID::PatrolBoatHull,   "patrol_boat.glb",  "Patrol Boat",    7.80f, -0.40f, true},
    {MeshID::CarWheel,         "car_wheel.glb",    "Alloy Car Wheel",  0.00f, 0.00f, false},
    {MeshID::TruckWheel,       "truck_wheel.glb",  "Heavy Truck Wheel",0.00f, 0.00f, false}
}};

struct VehicleCfgOverride {
    bool hasYaw = false;
    float yawDeg = 0.0f;
    float scale = 1.0f;
    float yOffset = 0.0f;
    bool keepProceduralWheels = false;
};

struct GlbRegistryState {
    std::array<GlbVehicleOverrideInfo, static_cast<size_t>(MeshID::Count)> overrides{};
    std::vector<ProceduralTexture> albedoLayers;
    std::vector<ProceduralTexture> normalLayers;
    bool anyLoaded = false;
};

GlbRegistryState& registry() {
    static GlbRegistryState s_reg;
    return s_reg;
}

std::string getExecutableDir() {
    char buf[MAX_PATH] = {};
    DWORD len = GetModuleFileNameA(nullptr, buf, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return ".";
    std::filesystem::path p(buf);
    return p.parent_path().string();
}

std::string findAssetSubDir(const char* subDir) {
    const std::string exeDir = getExecutableDir();
    const std::vector<std::filesystem::path> candidates = {
        std::filesystem::path("assets") / subDir,
        std::filesystem::path("../assets") / subDir,
        std::filesystem::path("../../assets") / subDir,
        std::filesystem::path("../../../assets") / subDir,
        std::filesystem::path(exeDir) / "assets" / subDir,
        std::filesystem::path(exeDir) / "../assets" / subDir,
        std::filesystem::path(exeDir) / "../../assets" / subDir,
        std::filesystem::path(exeDir) / "../../../assets" / subDir
    };
    for (const auto& c : candidates) {
        std::error_code ec;
        if (std::filesystem::exists(c, ec) && std::filesystem::is_directory(c, ec)) {
            return c.string();
        }
    }
    return {};
}

std::string findVehiclesAssetDir() {
    return findAssetSubDir("vehicles");
}

bool meshIdFromName(const std::string& rawName, MeshID& outId) {
    std::string key = rawName;
    for (char& c : key) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    static const std::unordered_map<std::string, MeshID> kNames = {
        {"groundquad", MeshID::GroundQuad}, {"roadsegment", MeshID::RoadSegment},
        {"sidewalkblock", MeshID::SidewalkBlock}, {"skyscrapertower", MeshID::SkyscraperTower},
        {"skyscraperglass", MeshID::SkyscraperGlass}, {"midrisebuilding", MeshID::MidriseBuilding},
        {"villabuilding", MeshID::VillaBuilding}, {"warehousebuilding", MeshID::WarehouseBuilding},
        {"bankbuilding", MeshID::BankBuilding}, {"jewelrystore", MeshID::JewelryStore},
        {"cornerstore", MeshID::CornerStore}, {"bridgedeck", MeshID::BridgeDeck},
        {"pierwood", MeshID::PierWood}, {"streetlamp", MeshID::StreetLamp},
        {"trafficlight", MeshID::TrafficLight}, {"trafficsignalbulb", MeshID::TrafficSignalBulb},
        {"treetrunk", MeshID::TreeTrunk}, {"treecanopy", MeshID::TreeCanopy},
        {"palmtrunk", MeshID::PalmTrunk}, {"palmfronds", MeshID::PalmFronds},
        {"bushcluster", MeshID::BushCluster}, {"firehydrant", MeshID::FireHydrant},
        {"mailbox", MeshID::Mailbox}, {"busstop", MeshID::BusStop},
        {"benchprop", MeshID::BenchProp}, {"trashbin", MeshID::TrashBin},
        {"crateprop", MeshID::CrateProp}, {"sportscarbody", MeshID::SportsCarBody},
        {"sedanbody", MeshID::SedanBody}, {"musclecarbody", MeshID::MuscleCarBody},
        {"suvbody", MeshID::SUVBody}, {"pickuptruckbody", MeshID::PickupTruckBody},
        {"semiboxtruckbody", MeshID::SemiBoxTruckBody}, {"policecarbody", MeshID::PoliceCarBody},
        {"carwheel", MeshID::CarWheel}, {"truckwheel", MeshID::TruckWheel},
        {"speedboathull", MeshID::SpeedBoatHull}, {"patrolboathull", MeshID::PatrolBoatHull},
        {"weaponrifle", MeshID::WeaponRifle}, {"weaponrocketlauncher", MeshID::WeaponRocketLauncher},
        {"weaponlasergun", MeshID::WeaponLaserGun}, {"tankhull", MeshID::TankHull},
        {"tankturret", MeshID::TankTurret}, {"fighterjet", MeshID::FighterJet},
        {"helicopterbody", MeshID::HelicopterBody}, {"helicopterrotor", MeshID::HelicopterRotor},
        {"bomb", MeshID::Bomb}, {"missile", MeshID::Missile}, {"rubblechunk", MeshID::RubbleChunk},
        {"enterablehall", MeshID::EnterableHall}, {"pinetrunk", MeshID::PineTrunk},
        {"pinecanopy", MeshID::PineCanopy}, {"willowtrunk", MeshID::WillowTrunk},
        {"willowcanopy", MeshID::WillowCanopy}, {"birchtrunk", MeshID::BirchTrunk},
        {"birchcanopy", MeshID::BirchCanopy}, {"cypresstrunk", MeshID::CypressTrunk},
        {"cypresscanopy", MeshID::CypressCanopy}, {"blossomtrunk", MeshID::BlossomTrunk},
        {"blossomcanopy", MeshID::BlossomCanopy}, {"policestation", MeshID::PoliceStation},
        {"ferriswheelframe", MeshID::FerrisWheelFrame}, {"ferriswheelrim", MeshID::FerrisWheelRim},
        {"ferrisgondola", MeshID::FerrisGondola}, {"carouselcanopy", MeshID::CarouselCanopy},
        {"carouselhorse", MeshID::CarouselHorse}, {"coasterpillar", MeshID::CoasterPillar},
        {"coastercar", MeshID::CoasterCar}, {"droptowermast", MeshID::DropTowerMast},
        {"droptowerring", MeshID::DropTowerRing}, {"carnivalbooth", MeshID::CarnivalBooth},
        {"animalsquirrel", MeshID::AnimalSquirrel}, {"beehive", MeshID::BeeHive},
        {"zoofence", MeshID::ZooFence}, {"animalelephant", MeshID::AnimalElephant},
        {"animalgiraffe", MeshID::AnimalGiraffe}, {"animallion", MeshID::AnimalLion},
        {"animalbear", MeshID::AnimalBear}, {"animalzebra", MeshID::AnimalZebra},
        {"animalpenguin", MeshID::AnimalPenguin}, {"animaldeer", MeshID::AnimalDeer},
        {"birdpigeon", MeshID::BirdPigeon}, {"birdgull", MeshID::BirdGull},
        {"hospital", MeshID::Hospital}, {"ambulancebody", MeshID::AmbulanceBody},
        {"tombstone", MeshID::Tombstone}, {"gravemausoleum", MeshID::GraveMausoleum},
        {"cemeterygate", MeshID::CemeteryGate}, {"beachbar", MeshID::BeachBar},
        {"beachumbrella", MeshID::BeachUmbrella}, {"rainumbrella", MeshID::RainUmbrella},
        {"animaldog", MeshID::AnimalDog}, {"animalcat", MeshID::AnimalCat},
        {"hotelcasino", MeshID::HotelCasino}, {"slotmachine", MeshID::SlotMachine},
        {"casinotable", MeshID::CasinoTable}, {"deliverykiosk", MeshID::DeliveryKiosk},
        {"deliverypackage", MeshID::DeliveryPackage}, {"rangerkiosk", MeshID::RangerKiosk},
        {"seacave", MeshID::SeaCave}, {"coralreefcluster", MeshID::CoralReefCluster},
        {"fish", MeshID::Fish}, {"parkelevatorpavilion", MeshID::ParkElevatorPavilion},
        {"parkelevatorcabin", MeshID::ParkElevatorCabin}, {"undergroundbase", MeshID::UndergroundBase},
        {"animalsloth", MeshID::AnimalSloth}, {"schoolbuilding", MeshID::SchoolBuilding},
        {"dragonbody", MeshID::DragonBody}, {"dragonwingl", MeshID::DragonWingL},
        {"dragonwingr", MeshID::DragonWingR}, {"fireball", MeshID::Fireball},
        {"cavebat", MeshID::CaveBat}, {"graveyardghost", MeshID::GraveyardGhost},
        {"slidingdoorpanel", MeshID::SlidingDoorPanel},
        {"cliffboulder", MeshID::CliffBoulder}, {"cliffdebriscluster", MeshID::CliffDebrisCluster},
        {"dinotrex", MeshID::DinoTRex}, {"dinotriceratops", MeshID::DinoTriceratops}, {"dinobrachiosaurus", MeshID::DinoBrachiosaurus},
        {"animaltiger", MeshID::AnimalTiger}, {"waterdragonbody", MeshID::WaterDragonBody},
        {"dragonwingmembrane", MeshID::DragonWingMembrane}, {"waterdragonwingmembrane", MeshID::WaterDragonWingMembrane},
        {"kaijuegg", MeshID::KaijuEgg}, {"kaijutitan", MeshID::KaijuTitan},
        {"charhead", MeshID::CharHead}, {"charhairshort", MeshID::CharHairShort},
        {"charhairlong", MeshID::CharHairLong}, {"charcap", MeshID::CharCap},
        {"chartorsoshirt", MeshID::CharTorsoShirt}, {"chartorsojacket", MeshID::CharTorsoJacket},
        {"charlegspants", MeshID::CharLegsPants}
    };
    auto it = kNames.find(key);
    if (it == kNames.end()) return false;
    outId = it->second;
    return true;
}

std::string toLowerCopy(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::unordered_map<std::string, VehicleCfgOverride> parseVehiclesCfg(const std::filesystem::path& cfgPath) {
    std::unordered_map<std::string, VehicleCfgOverride> map;
    std::ifstream f(cfgPath);
    if (!f.is_open()) return map;

    std::string line;
    while (std::getline(f, line)) {
        const size_t hashPos = line.find('#');
        if (hashPos != std::string::npos) line.resize(hashPos);
        std::istringstream iss(line);
        std::string filename;
        if (!(iss >> filename) || filename.empty()) continue;

        VehicleCfgOverride cfg{};
        float yaw = 0.0f, sc = 1.0f, yOff = 0.0f;
        int keepW = 0;
        if (iss >> yaw) {
            cfg.hasYaw = true;
            cfg.yawDeg = yaw;
        }
        if (iss >> sc) {
            cfg.scale = clampf(sc, 0.05f, 20.0f);
        }
        if (iss >> yOff) {
            cfg.yOffset = clampf(yOff, -5.0f, 5.0f);
        }
        if (iss >> keepW) {
            cfg.keepProceduralWheels = (keepW != 0);
        }
        map[toLowerCopy(filename)] = cfg;
    }
    return map;
}

} // namespace

// ============================================================================
// Public GlbLoader Implementation
// ============================================================================
GlbLoadResult GlbLoader::loadGlbFile(const std::string& filePath,
                                     float targetLengthMeters,
                                     float yOffsetMeters,
                                     bool autoOrientZ,
                                     float extraYawDeg,
                                     float extraScale,
                                     bool hasCustomYaw,
                                     GlbRigMode rigMode) {
    GlbLoadResult res;

    // 1. Read entire .glb binary file
    std::ifstream f(filePath, std::ios::binary | std::ios::ate);
    if (!f.is_open()) {
        res.error = "Cannot open file: " + filePath;
        return res;
    }
    const std::streamoff fileSize = f.tellg();
    if (fileSize < 20) {
        res.error = "File too small to be a valid GLB (< 20 bytes).";
        return res;
    }
    std::vector<uint8_t> raw(static_cast<size_t>(fileSize));
    f.seekg(0, std::ios::beg);
    if (!f.read(reinterpret_cast<char*>(raw.data()), fileSize)) {
        res.error = "Failed to read GLB bytes.";
        return res;
    }

    // 2. Parse GLB 12-byte header
    uint32_t magic = 0, version = 0, totalLen = 0;
    std::memcpy(&magic, raw.data() + 0, 4);
    std::memcpy(&version, raw.data() + 4, 4);
    std::memcpy(&totalLen, raw.data() + 8, 4);
    if (magic != 0x46546C67u) { // "glTF"
        res.error = "Invalid GLB magic header (expected 0x46546C67 'glTF').";
        return res;
    }
    if (version != 2u) {
        res.error = "Unsupported glTF version " + std::to_string(version) + " (expected 2).";
        return res;
    }

    // 3. Locate JSON chunk (0x4E4F534A) and BIN chunk (0x004E4942)
    const char* jsonPtr = nullptr;
    size_t jsonLen = 0;
    std::vector<uint8_t> binData;

    size_t cursor = 12;
    const size_t maxBytes = std::min(raw.size(), static_cast<size_t>(totalLen));
    while (cursor + 8 <= maxBytes) {
        uint32_t chunkLen = 0, chunkType = 0;
        std::memcpy(&chunkLen, raw.data() + cursor, 4);
        std::memcpy(&chunkType, raw.data() + cursor + 4, 4);
        cursor += 8;
        if (cursor + chunkLen > maxBytes) break;

        if (chunkType == 0x4E4F534Au && !jsonPtr) {
            jsonPtr = reinterpret_cast<const char*>(raw.data() + cursor);
            jsonLen = chunkLen;
        } else if (chunkType == 0x004E4942u && binData.empty()) {
            binData.assign(raw.begin() + static_cast<ptrdiff_t>(cursor),
                           raw.begin() + static_cast<ptrdiff_t>(cursor + chunkLen));
        }
        cursor += chunkLen;
    }

    if (!jsonPtr || jsonLen == 0) {
        res.error = "GLB missing required JSON chunk.";
        return res;
    }

    // 4. Parse JSON document
    JsonValue root;
    JsonParser parser(jsonPtr, jsonLen);
    if (!parser.parse(root) || !root.isObject()) {
        res.error = "Failed to parse GLB JSON chunk.";
        return res;
    }

    // Check for unsupported required extensions (e.g., Draco compression)
    if (const JsonValue* reqExt = root.get("extensionsRequired"); reqExt && reqExt->isArray()) {
        for (const auto& e : reqExt->arrVal) {
            if (e.asString() == "KHR_draco_mesh_compression") {
                res.error = "GLB requires KHR_draco_mesh_compression (please export uncompressed glTF 2.0 .glb).";
                return res;
            }
        }
    }

    // 5. Parse bufferViews
    std::vector<GltfBufferView> bufferViews;
    if (const JsonValue* bvs = root.get("bufferViews"); bvs && bvs->isArray()) {
        bufferViews.reserve(bvs->arrVal.size());
        for (const auto& bvJson : bvs->arrVal) {
            GltfBufferView bv{};
            if (const auto* v = bvJson.get("byteOffset")) bv.byteOffset = v->asUInt(0);
            if (const auto* v = bvJson.get("byteLength")) bv.byteLength = v->asUInt(0);
            if (const auto* v = bvJson.get("byteStride")) bv.byteStride = v->asUInt(0);
            bufferViews.push_back(bv);
        }
    }

    // 6. Parse accessors
    std::vector<GltfAccessor> accessors;
    if (const JsonValue* accs = root.get("accessors"); accs && accs->isArray()) {
        accessors.reserve(accs->arrVal.size());
        for (const auto& aJson : accs->arrVal) {
            GltfAccessor a{};
            if (const auto* v = aJson.get("bufferView"))    a.bufferView = v->asInt(-1);
            if (const auto* v = aJson.get("byteOffset"))    a.byteOffset = v->asUInt(0);
            if (const auto* v = aJson.get("componentType")) a.componentType = v->asUInt(0);
            if (const auto* v = aJson.get("count"))         a.count = v->asUInt(0);
            if (const auto* v = aJson.get("type"))          a.numComponents = accessorTypeComponents(v->asString());
            if (const auto* v = aJson.get("normalized"))    a.normalized = v->asBool(false);
            accessors.push_back(a);
        }
    }

    // 7. Parse images & textures
    std::vector<GltfImageSource> images;
    if (const JsonValue* imgs = root.get("images"); imgs && imgs->isArray()) {
        images.reserve(imgs->arrVal.size());
        for (const auto& imJson : imgs->arrVal) {
            GltfImageSource src{};
            if (const auto* v = imJson.get("bufferView")) src.bufferView = v->asInt(-1);
            if (const auto* v = imJson.get("uri"))        src.uri = v->asString();
            images.push_back(std::move(src));
        }
    }

    std::vector<int> textureToImage;
    if (const JsonValue* texs = root.get("textures"); texs && texs->isArray()) {
        textureToImage.reserve(texs->arrVal.size());
        for (const auto& tJson : texs->arrVal) {
            int imgIdx = -1;
            if (const auto* v = tJson.get("source")) imgIdx = v->asInt(-1);
            textureToImage.push_back(imgIdx);
        }
    }

    // 8. Parse materials
    std::vector<GltfMaterial> materials;
    if (const JsonValue* mats = root.get("materials"); mats && mats->isArray()) {
        materials.reserve(mats->arrVal.size());
        for (const auto& mJson : mats->arrVal) {
            GltfMaterial mat{};
            if (const auto* nm = mJson.get("name"); nm && nm->isString()) {
                mat.name = nm->strVal;
            }
            if (const auto* pbr = mJson.get("pbrMetallicRoughness"); pbr && pbr->isObject()) {
                if (const auto* bcf = pbr->get("baseColorFactor"); bcf && bcf->isArray() && bcf->arrVal.size() >= 3) {
                    mat.baseColorFactor.x = clampf(bcf->arrVal[0].asFloat(1.0f), 0.0f, 1.0f);
                    mat.baseColorFactor.y = clampf(bcf->arrVal[1].asFloat(1.0f), 0.0f, 1.0f);
                    mat.baseColorFactor.z = clampf(bcf->arrVal[2].asFloat(1.0f), 0.0f, 1.0f);
                    if (bcf->arrVal.size() >= 4) mat.baseColorFactor.w = clampf(bcf->arrVal[3].asFloat(1.0f), 0.0f, 1.0f);
                }
                if (const auto* rf = pbr->get("roughnessFactor")) {
                    mat.roughnessFactor = clampf(rf->asFloat(0.45f), 0.04f, 1.0f);
                }
                if (const auto* mf = pbr->get("metallicFactor")) {
                    mat.metallicFactor = clampf(mf->asFloat(0.15f), 0.0f, 1.0f);
                }
                if (const auto* bct = pbr->get("baseColorTexture"); bct && bct->isObject()) {
                    if (const auto* idx = bct->get("index")) mat.baseColorTexIdx = idx->asInt(-1);
                }
                if (const auto* mrt = pbr->get("metallicRoughnessTexture"); mrt && mrt->isObject()) {
                    if (const auto* idx = mrt->get("index")) mat.metallicRoughnessTexIdx = idx->asInt(-1);
                }
            }
            if (const auto* nt = mJson.get("normalTexture"); nt && nt->isObject()) {
                if (const auto* idx = nt->get("index")) mat.normalTexIdx = idx->asInt(-1);
                if (const auto* sc = nt->get("scale"))  mat.normalScale = clampf(sc->asFloat(1.0f), 0.0f, 3.0f);
            }
            if (const auto* ot = mJson.get("occlusionTexture"); ot && ot->isObject()) {
                if (const auto* idx = ot->get("index"))    mat.occlusionTexIdx = idx->asInt(-1);
                if (const auto* st = ot->get("strength"))  mat.occlusionStrength = clampf(st->asFloat(1.0f), 0.0f, 1.0f);
            }
            if (const auto* ef = mJson.get("emissiveFactor"); ef && ef->isArray() && ef->arrVal.size() >= 3) {
                float er = ef->arrVal[0].asFloat(0.0f);
                float eg = ef->arrVal[1].asFloat(0.0f);
                float eb = ef->arrVal[2].asFloat(0.0f);
                mat.emissiveStrength = std::max({er, eg, eb}) * 2.5f;
            }
            if (const auto* ds = mJson.get("doubleSided")) {
                mat.doubleSided = ds->asBool(false);
            }
            if (const auto* exts = mJson.get("extensions"); exts && exts->isObject()) {
                if (const auto* cc = exts->get("KHR_materials_clearcoat"); cc && cc->isObject()) {
                    if (const auto* cf = cc->get("clearcoatFactor")) {
                        mat.clearcoatFactor = clampf(cf->asFloat(0.0f), 0.0f, 1.0f);
                    }
                }
                if (const auto* em = exts->get("KHR_materials_emissive_strength"); em && em->isObject()) {
                    if (const auto* es = em->get("emissiveStrength")) {
                        mat.emissiveStrength = std::max(mat.emissiveStrength, clampf(es->asFloat(0.0f), 0.0f, 10.0f));
                    }
                }
            }
            materials.push_back(mat);
        }
    }
    res.materialCount = static_cast<uint32_t>(materials.size());

    // 9. Collect distinct (baseColor, metallicRoughness, normal, occlusion) texture sets used across materials
    struct TexPairKey {
        int baseImg = -1;
        int mrImg = -1;
        int normImg = -1;
        int occImg = -1;
        float roughScale = 0.45f;
        float metalScale = 0.15f;
        float normScale = 1.0f;
        float occStrength = 1.0f;
    };
    std::vector<TexPairKey> uniqueTexPairs;
    std::vector<int> materialToSlot(materials.size(), -1);
    bool anyMaterialHasTexture = false;
    bool anyMaterialUntextured = false;

    for (size_t mi = 0; mi < materials.size(); ++mi) {
        auto resolveImg = [&](int texIdx) -> int {
            if (texIdx >= 0 && static_cast<size_t>(texIdx) < textureToImage.size()) {
                int ii = textureToImage[static_cast<size_t>(texIdx)];
                if (ii >= 0 && static_cast<size_t>(ii) < images.size()) return ii;
            }
            return -1;
        };
        int baseImg = resolveImg(materials[mi].baseColorTexIdx);
        int mrImg   = resolveImg(materials[mi].metallicRoughnessTexIdx);
        int normImg = resolveImg(materials[mi].normalTexIdx);
        int occImg  = resolveImg(materials[mi].occlusionTexIdx);
        if (baseImg >= 0) {
            anyMaterialHasTexture = true;
            int found = -1;
            for (size_t k = 0; k < uniqueTexPairs.size(); ++k) {
                if (uniqueTexPairs[k].baseImg == baseImg && uniqueTexPairs[k].mrImg == mrImg &&
                    uniqueTexPairs[k].normImg == normImg && uniqueTexPairs[k].occImg == occImg) {
                    found = static_cast<int>(k);
                    break;
                }
            }
            if (found < 0) {
                found = static_cast<int>(uniqueTexPairs.size());
                uniqueTexPairs.push_back({
                    baseImg, mrImg, normImg, occImg,
                    materials[mi].roughnessFactor, materials[mi].metallicFactor,
                    materials[mi].normalScale, materials[mi].occlusionStrength
                });
            }
            materialToSlot[mi] = found;
        } else {
            anyMaterialUntextured = true;
        }
    }

    // Build 1024x1024 embedded Full-PBR texture layers:
    //   albedoRoughnessTex: RGB=sRGB BaseColor, A=Linear Roughness
    //   normalMetalAoTex:   RG=Tangent Normal XY, B=Linear Metallic, A=Baked AO
    const std::filesystem::path glbDir = std::filesystem::path(filePath).parent_path();
    bool useAtlas2x2 = false;
    int whiteSlot = -1;
    std::array<Vec4, 4> slotUvRect = {{
        {0.0f, 0.0f, 1.0f, 1.0f},
        {0.0f, 0.0f, 1.0f, 1.0f},
        {0.0f, 0.0f, 1.0f, 1.0f},
        {0.0f, 0.0f, 1.0f, 1.0f}
    }};

    if (anyMaterialHasTexture) {
        const size_t texCount = uniqueTexPairs.size();
        useAtlas2x2 = (texCount > 1) || (texCount == 1 && anyMaterialUntextured);
        const uint32_t tileSize = useAtlas2x2 ? (ASSET_TEX_SIZE / 2u) : ASSET_TEX_SIZE;

        res.albedoRoughnessTex.width = ASSET_TEX_SIZE;
        res.albedoRoughnessTex.height = ASSET_TEX_SIZE;
        res.albedoRoughnessTex.rgba.assign(size_t(ASSET_TEX_SIZE) * ASSET_TEX_SIZE * 4u, 255u);
        res.normalMetalAoTex.width = ASSET_TEX_SIZE;
        res.normalMetalAoTex.height = ASSET_TEX_SIZE;
        res.normalMetalAoTex.rgba.assign(size_t(ASSET_TEX_SIZE) * ASSET_TEX_SIZE * 4u, 255u);
        for (size_t i = 0; i < res.albedoRoughnessTex.rgba.size(); i += 4) {
            res.albedoRoughnessTex.rgba[i + 3] = static_cast<uint8_t>(0.45f * 255.0f);
            res.normalMetalAoTex.rgba[i + 0] = 128; // Flat tangent normal X=0
            res.normalMetalAoTex.rgba[i + 1] = 128; // Flat tangent normal Y=0
            res.normalMetalAoTex.rgba[i + 2] = 0;   // Dielectric default metallic
            res.normalMetalAoTex.rgba[i + 3] = 255; // Full AO = 1.0
        }

        const size_t maxSlots = useAtlas2x2 ? (anyMaterialUntextured ? 3u : 4u) : 1u;
        if (useAtlas2x2 && anyMaterialUntextured) {
            whiteSlot = 3; // Bottom-right quadrant stays neutral white/flat for untextured primitives
        }

        bool anyDecoded = false;
        const size_t slotsToDecode = std::min(texCount, maxSlots);
        for (size_t s = 0; s < slotsToDecode; ++s) {
            std::vector<uint8_t> encodedBase, rgbaBase;
            if (!loadImageBytes(images[static_cast<size_t>(uniqueTexPairs[s].baseImg)],
                                bufferViews, binData, glbDir, encodedBase)) {
                continue;
            }
            if (!decodeImageMemoryWIC(encodedBase.data(), encodedBase.size(), tileSize, tileSize, rgbaBase)) {
                continue;
            }

            // Optional metallicRoughnessTexture (glTF spec: G = roughness, B = metallic)
            std::vector<uint8_t> rgbaMr;
            bool hasMr = false;
            if (uniqueTexPairs[s].mrImg >= 0) {
                std::vector<uint8_t> encodedMr;
                if (loadImageBytes(images[static_cast<size_t>(uniqueTexPairs[s].mrImg)],
                                   bufferViews, binData, glbDir, encodedMr)) {
                    hasMr = decodeImageMemoryWIC(encodedMr.data(), encodedMr.size(), tileSize, tileSize, rgbaMr);
                }
            }
            // Optional tangent-space normalTexture (RG = tangent normal XY)
            std::vector<uint8_t> rgbaNorm;
            bool hasNorm = false;
            if (uniqueTexPairs[s].normImg >= 0) {
                std::vector<uint8_t> encodedNorm;
                if (loadImageBytes(images[static_cast<size_t>(uniqueTexPairs[s].normImg)],
                                   bufferViews, binData, glbDir, encodedNorm)) {
                    hasNorm = decodeImageMemoryWIC(encodedNorm.data(), encodedNorm.size(), tileSize, tileSize, rgbaNorm);
                }
            }
            // Optional occlusionTexture (glTF spec: R = baked AO; may share image with mrImg ORM!)
            std::vector<uint8_t> rgbaOcc;
            bool hasOcc = false;
            const bool occSharesMr = (uniqueTexPairs[s].occImg >= 0 && uniqueTexPairs[s].occImg == uniqueTexPairs[s].mrImg && hasMr);
            if (uniqueTexPairs[s].occImg >= 0 && !occSharesMr) {
                std::vector<uint8_t> encodedOcc;
                if (loadImageBytes(images[static_cast<size_t>(uniqueTexPairs[s].occImg)],
                                   bufferViews, binData, glbDir, encodedOcc)) {
                    hasOcc = decodeImageMemoryWIC(encodedOcc.data(), encodedOcc.size(), tileSize, tileSize, rgbaOcc);
                }
            }

            const uint32_t ox = useAtlas2x2 ? (static_cast<uint32_t>(s & 1u) * tileSize) : 0u;
            const uint32_t oy = useAtlas2x2 ? (static_cast<uint32_t>((s >> 1u) & 1u) * tileSize) : 0u;
            const float roughFactor = uniqueTexPairs[s].roughScale;
            const float metalFactor = uniqueTexPairs[s].metalScale;
            const float normScale   = uniqueTexPairs[s].normScale;
            const float occStr      = uniqueTexPairs[s].occStrength;

            for (uint32_t y = 0; y < tileSize; ++y) {
                const uint8_t* srcRow  = rgbaBase.data() + size_t(y) * tileSize * 4u;
                const uint8_t* mrRow   = hasMr   ? (rgbaMr.data()   + size_t(y) * tileSize * 4u) : nullptr;
                const uint8_t* nrmRow  = hasNorm ? (rgbaNorm.data() + size_t(y) * tileSize * 4u) : nullptr;
                const uint8_t* occRow  = occSharesMr ? mrRow : (hasOcc ? (rgbaOcc.data() + size_t(y) * tileSize * 4u) : nullptr);
                uint8_t* dstAlbRow = res.albedoRoughnessTex.rgba.data() + (size_t(oy + y) * ASSET_TEX_SIZE + ox) * 4u;
                uint8_t* dstNrmRow = res.normalMetalAoTex.rgba.data()   + (size_t(oy + y) * ASSET_TEX_SIZE + ox) * 4u;
                for (uint32_t x = 0; x < tileSize; ++x) {
                    dstAlbRow[x * 4 + 0] = srcRow[x * 4 + 0];
                    dstAlbRow[x * 4 + 1] = srcRow[x * 4 + 1];
                    dstAlbRow[x * 4 + 2] = srcRow[x * 4 + 2];
                    float r = roughFactor;
                    float m = metalFactor;
                    if (mrRow) {
                        r = clampf((float(mrRow[x * 4 + 1]) / 255.0f) * roughFactor, 0.04f, 1.0f);
                        m = clampf((float(mrRow[x * 4 + 2]) / 255.0f) * metalFactor, 0.0f, 1.0f);
                    }
                    dstAlbRow[x * 4 + 3] = static_cast<uint8_t>(clampf(r * 255.0f + 0.5f, 10.0f, 255.0f));

                    float nx = 0.0f, ny = 0.0f;
                    if (nrmRow) {
                        nx = clampf(((float(nrmRow[x * 4 + 0]) / 255.0f) * 2.0f - 1.0f) * normScale, -0.96f, 0.96f);
                        ny = clampf(((float(nrmRow[x * 4 + 1]) / 255.0f) * 2.0f - 1.0f) * normScale, -0.96f, 0.96f);
                    }
                    float aoVal = 1.0f;
                    if (occRow) {
                        aoVal = lerpf(1.0f, float(occRow[x * 4 + 0]) / 255.0f, occStr);
                    }
                    dstNrmRow[x * 4 + 0] = static_cast<uint8_t>(clampf((nx * 0.5f + 0.5f) * 255.0f + 0.5f, 0.0f, 255.0f));
                    dstNrmRow[x * 4 + 1] = static_cast<uint8_t>(clampf((ny * 0.5f + 0.5f) * 255.0f + 0.5f, 0.0f, 255.0f));
                    dstNrmRow[x * 4 + 2] = static_cast<uint8_t>(clampf(m * 255.0f + 0.5f, 0.0f, 255.0f));
                    dstNrmRow[x * 4 + 3] = static_cast<uint8_t>(clampf(aoVal * 255.0f + 0.5f, 20.0f, 255.0f));
                }
            }
            anyDecoded = true;
        }

        if (useAtlas2x2) {
            constexpr float pad = 2.0f / float(ASSET_TEX_SIZE);
            slotUvRect[0] = {0.0f + pad, 0.0f + pad, 0.5f - 2.0f * pad, 0.5f - 2.0f * pad};
            slotUvRect[1] = {0.5f + pad, 0.0f + pad, 0.5f - 2.0f * pad, 0.5f - 2.0f * pad};
            slotUvRect[2] = {0.0f + pad, 0.5f + pad, 0.5f - 2.0f * pad, 0.5f - 2.0f * pad};
            slotUvRect[3] = {0.5f + pad, 0.5f + pad, 0.5f - 2.0f * pad, 0.5f - 2.0f * pad};
        }

        res.hasEmbeddedTexture = anyDecoded;
        if (!anyDecoded) {
            res.albedoRoughnessTex.rgba.clear();
            res.albedoRoughnessTex.width = 0;
            res.albedoRoughnessTex.height = 0;
            res.normalMetalAoTex.rgba.clear();
            res.normalMetalAoTex.width = 0;
            res.normalMetalAoTex.height = 0;
        }
    }

    // 10. Helper to append one glTF mesh under a world transform matrix
    const JsonValue* meshesJson = root.get("meshes");
    if (!meshesJson || !meshesJson->isArray() || meshesJson->arrVal.empty()) {
        res.error = "GLB contains no meshes.";
        return res;
    }

    MeshData combined;
    struct NodeVertSpan {
        uint32_t startVert = 0;
        uint32_t endVert = 0;
        std::string nodeName;
    };
    std::vector<NodeVertSpan> nodeSpans;
    auto appendMesh = [&](int meshIdx, const Mat4& worldMat, const std::string& nodeName) {
        if (meshIdx < 0 || static_cast<size_t>(meshIdx) >= meshesJson->arrVal.size()) return;
        const JsonValue& meshObj = meshesJson->arrVal[static_cast<size_t>(meshIdx)];
        const JsonValue* prims = meshObj.get("primitives");
        if (!prims || !prims->isArray()) return;
        const uint32_t spanStart = static_cast<uint32_t>(combined.vertices.size());

        const bool mirrorWinding = (det3x3(worldMat) < 0.0f);
        const Mat4 normalMat = transposeMat4(worldMat.inverse());

        for (const auto& prim : prims->arrVal) {
            const int mode = prim.get("mode") ? prim.get("mode")->asInt(4) : 4;
            if (mode != 4 && mode != 5 && mode != 6) continue; // Only triangle modes (LIST/STRIP/FAN)

            const JsonValue* attrs = prim.get("attributes");
            if (!attrs || !attrs->isObject()) continue;
            const JsonValue* posAttr = attrs->get("POSITION");
            if (!posAttr || !posAttr->isNumber()) continue;
            const int posAccIdx = posAttr->asInt(-1);
            if (posAccIdx < 0 || static_cast<size_t>(posAccIdx) >= accessors.size()) continue;

            const auto& posAcc = accessors[static_cast<size_t>(posAccIdx)];
            if (posAcc.count == 0) continue;

            const int nrmAccIdx = attrs->get("NORMAL")     ? attrs->get("NORMAL")->asInt(-1)     : -1;
            const int tanAccIdx = attrs->get("TANGENT")    ? attrs->get("TANGENT")->asInt(-1)    : -1;
            const int uv0AccIdx = attrs->get("TEXCOORD_0") ? attrs->get("TEXCOORD_0")->asInt(-1) : -1;
            const int colAccIdx = attrs->get("COLOR_0")    ? attrs->get("COLOR_0")->asInt(-1)    : -1;
            const int idxAccIdx = prim.get("indices")      ? prim.get("indices")->asInt(-1)      : -1;
            const int matIdx    = prim.get("material")     ? prim.get("material")->asInt(-1)     : -1;

            const bool hasNormals  = (nrmAccIdx >= 0 && static_cast<size_t>(nrmAccIdx) < accessors.size());
            const bool hasTangents = (tanAccIdx >= 0 && static_cast<size_t>(tanAccIdx) < accessors.size());
            const bool hasUV0      = (uv0AccIdx >= 0 && static_cast<size_t>(uv0AccIdx) < accessors.size());
            const bool hasColor0   = (colAccIdx >= 0 && static_cast<size_t>(colAccIdx) < accessors.size());

            GltfMaterial mat{};
            int texSlot = -1;
            if (matIdx >= 0 && static_cast<size_t>(matIdx) < materials.size()) {
                mat = materials[static_cast<size_t>(matIdx)];
                texSlot = materialToSlot[static_cast<size_t>(matIdx)];
            }
            const bool primUsesTex = res.hasEmbeddedTexture && (texSlot >= 0);
            const int mappedSlot = primUsesTex ? std::min(texSlot, useAtlas2x2 ? (whiteSlot >= 0 ? 2 : 3) : 0) : whiteSlot;

            // Pack per-primitive glTF PBR scalars into Vertex::boneData (unused for rigid vehicles!)
            // x = roughnessFactor, y = metallicFactor, z = emissiveStrength, w = clearcoatFactor
            float clearcoat = mat.clearcoatFactor;
            if (clearcoat < 0.0f) {
                clearcoat = clampf((1.0f - mat.roughnessFactor) * 0.95f, 0.05f, 0.92f);
            }
            const Vec4 primPbrPack{
                clampf(mat.roughnessFactor, 0.04f, 1.0f),
                clampf(mat.metallicFactor, 0.0f, 1.0f),
                clampf(mat.emissiveStrength, 0.0f, 10.0f),
                clampf(clearcoat, 0.0f, 1.0f)
            };

            const uint32_t baseVertex = static_cast<uint32_t>(combined.vertices.size());
            const size_t baseIndexOffset = combined.indices.size();
            combined.vertices.reserve(combined.vertices.size() + posAcc.count);

            for (uint32_t v = 0; v < posAcc.count; ++v) {
                float pArr[4] = {0, 0, 0, 1};
                readAccessorFloats(posAcc, bufferViews, binData, v, pArr, 3);
                Vec3 pos = worldMat.transformPoint({pArr[0], pArr[1], pArr[2]});

                Vec3 nrm{0.0f, 1.0f, 0.0f};
                if (hasNormals) {
                    float nArr[4] = {0, 1, 0, 0};
                    if (readAccessorFloats(accessors[static_cast<size_t>(nrmAccIdx)], bufferViews, binData, v, nArr, 3)) {
                        nrm = transformNormal(normalMat, {nArr[0], nArr[1], nArr[2]});
                    }
                }

                Vec4 tang{1.0f, 0.0f, 0.0f, 1.0f};
                if (hasTangents) {
                    float tArr[4] = {1, 0, 0, 1};
                    if (readAccessorFloats(accessors[static_cast<size_t>(tanAccIdx)], bufferViews, binData, v, tArr, 4)) {
                        Vec3 td = transformDir(worldMat, {tArr[0], tArr[1], tArr[2]});
                        float wSign = (tArr[3] >= 0.0f ? 1.0f : -1.0f) * (mirrorWinding ? -1.0f : 1.0f);
                        tang = makeOrthoTangent(nrm, td, wSign);
                    }
                }

                Vec2 uv{0.5f, 0.5f};
                if (hasUV0) {
                    float uvArr[4] = {0.5f, 0.5f, 0, 0};
                    if (readAccessorFloats(accessors[static_cast<size_t>(uv0AccIdx)], bufferViews, binData, v, uvArr, 2)) {
                        uv = {uvArr[0], uvArr[1]};
                    }
                }
                if (res.hasEmbeddedTexture && useAtlas2x2) {
                    if (primUsesTex && mappedSlot >= 0 && mappedSlot < 4) {
                        const Vec4& r = slotUvRect[static_cast<size_t>(mappedSlot)];
                        float fu = fractf(uv.x);
                        float fv = fractf(uv.y);
                        if (fu == 0.0f && uv.x > 0.5f) fu = 1.0f;
                        if (fv == 0.0f && uv.y > 0.5f) fv = 1.0f;
                        uv = {r.x + fu * r.z, r.y + fv * r.w};
                    } else if (whiteSlot >= 0 && whiteSlot < 4) {
                        const Vec4& r = slotUvRect[static_cast<size_t>(whiteSlot)];
                        uv = {r.x + 0.5f * r.z, r.y + 0.5f * r.w};
                    }
                }

                Vec4 col = mat.baseColorFactor;
                if (hasColor0) {
                    const auto& colAcc = accessors[static_cast<size_t>(colAccIdx)];
                    float cArr[4] = {1.0f, 1.0f, 1.0f, 1.0f};
                    if (readAccessorFloats(colAcc, bufferViews, binData, v, cArr, 4)) {
                        col.x *= clampf(cArr[0], 0.0f, 1.0f);
                        col.y *= clampf(cArr[1], 0.0f, 1.0f);
                        col.z *= clampf(cArr[2], 0.0f, 1.0f);
                    }
                }
                col.w = 1.0f; // AO channel = 1.0 (shader multiplies by SSAO + texture AO)
                if (rigMode == GlbRigMode::Human) {
                    // Explicit per-material selective tint mask packed into vertex alpha:
                    //   a = 0.45 -> keep original untinted PBR color (eyes, lips, belt, metal buckle/badge, white undershirt, shoes/soles!)
                    //   a = 1.00 -> multiply by character instance tint (skinCol, hairCol, shirtCol, pantsCol)!
                    const std::string mn = toLowerCopy(mat.name);
                    const bool noTint = (mn.find("notint") != std::string::npos) ||
                                        (mn.find("eye") != std::string::npos) ||
                                        (mn.find("brow") != std::string::npos) ||
                                        (mn.find("lip") != std::string::npos) ||
                                        (mn.find("belt") != std::string::npos) ||
                                        (mn.find("metal") != std::string::npos) ||
                                        (mn.find("shoe") != std::string::npos) ||
                                        (mn.find("sole") != std::string::npos) ||
                                        (mn.find("undershirt") != std::string::npos);
                    col.w = noTint ? 0.45f : 1.0f;
                }

                combined.vertices.push_back(Vertex{pos, nrm, tang, uv, col, primPbrPack});
            }

            // Read indices (or generate sequential indices for non-indexed primitives)
            std::vector<uint32_t> rawIdx;
            if (idxAccIdx >= 0 && static_cast<size_t>(idxAccIdx) < accessors.size()) {
                const auto& idxAcc = accessors[static_cast<size_t>(idxAccIdx)];
                rawIdx.resize(idxAcc.count);
                for (uint32_t i = 0; i < idxAcc.count; ++i) {
                    uint32_t ix = 0;
                    readAccessorIndex(idxAcc, bufferViews, binData, i, ix);
                    rawIdx[i] = (ix < posAcc.count) ? ix : 0u;
                }
            } else {
                rawIdx.resize(posAcc.count);
                for (uint32_t i = 0; i < posAcc.count; ++i) rawIdx[i] = i;
            }

            auto emitTri = [&](uint32_t a, uint32_t b, uint32_t c) {
                if (a == b || b == c || a == c) return;
                if (mirrorWinding) std::swap(b, c);
                combined.indices.push_back(baseVertex + a);
                combined.indices.push_back(baseVertex + b);
                combined.indices.push_back(baseVertex + c);
            };

            if (mode == 4) { // TRIANGLES
                for (size_t i = 0; i + 2 < rawIdx.size(); i += 3) {
                    emitTri(rawIdx[i], rawIdx[i + 1], rawIdx[i + 2]);
                }
            } else if (mode == 5) { // TRIANGLE_STRIP
                for (size_t i = 0; i + 2 < rawIdx.size(); ++i) {
                    if ((i & 1u) == 0u) emitTri(rawIdx[i], rawIdx[i + 1], rawIdx[i + 2]);
                    else                emitTri(rawIdx[i + 1], rawIdx[i], rawIdx[i + 2]);
                }
            } else if (mode == 6) { // TRIANGLE_FAN
                for (size_t i = 1; i + 1 < rawIdx.size(); ++i) {
                    emitTri(rawIdx[0], rawIdx[i], rawIdx[i + 1]);
                }
            }

            // Recompute smooth area-weighted normals / tangents if missing
            if (!hasNormals || !hasTangents) {
                const size_t vCount = posAcc.count;
                std::vector<Vec3> accN(vCount, Vec3{0.0f});
                std::vector<Vec3> accT(vCount, Vec3{0.0f});

                for (size_t i = baseIndexOffset; i + 2 < combined.indices.size(); i += 3) {
                    const uint32_t i0 = combined.indices[i + 0];
                    const uint32_t i1 = combined.indices[i + 1];
                    const uint32_t i2 = combined.indices[i + 2];
                    const Vec3& p0 = combined.vertices[i0].pos;
                    const Vec3& p1 = combined.vertices[i1].pos;
                    const Vec3& p2 = combined.vertices[i2].pos;
                    const Vec3 e1 = p1 - p0;
                    const Vec3 e2 = p2 - p0;
                    const Vec3 fn = cross(e1, e2);

                    if (!hasNormals) {
                        accN[i0 - baseVertex] += fn;
                        accN[i1 - baseVertex] += fn;
                        accN[i2 - baseVertex] += fn;
                    }
                    if (!hasTangents) {
                        const Vec2 d1 = combined.vertices[i1].uv - combined.vertices[i0].uv;
                        const Vec2 d2 = combined.vertices[i2].uv - combined.vertices[i0].uv;
                        const float det = d1.x * d2.y - d2.x * d1.y;
                        const Vec3 t = (std::abs(det) > 1e-7f) ? (e1 * d2.y - e2 * d1.y) * (1.0f / det) : e1;
                        accT[i0 - baseVertex] += t;
                        accT[i1 - baseVertex] += t;
                        accT[i2 - baseVertex] += t;
                    }
                }

                for (uint32_t v = 0; v < vCount; ++v) {
                    Vertex& vtx = combined.vertices[baseVertex + v];
                    if (!hasNormals) {
                        vtx.normal = (accN[v].lengthSq() > 1e-10f) ? normalize(accN[v]) : Vec3{0.0f, 1.0f, 0.0f};
                    }
                    if (!hasTangents) {
                        vtx.tangent = makeOrthoTangent(vtx.normal, accT[v], 1.0f);
                    }
                }
            }

            // Honor glTF 2.0 doubleSided=true materials under backface-culled G-Buffer rendering
            if (mat.doubleSided) {
                const uint32_t backBase = static_cast<uint32_t>(combined.vertices.size());
                const size_t primTriIdxCount = combined.indices.size() - baseIndexOffset;
                combined.vertices.reserve(combined.vertices.size() + posAcc.count);
                for (uint32_t v = 0; v < posAcc.count; ++v) {
                    Vertex bv = combined.vertices[baseVertex + v];
                    bv.normal = -bv.normal;
                    bv.tangent.w = -bv.tangent.w;
                    combined.vertices.push_back(bv);
                }
                combined.indices.reserve(combined.indices.size() + primTriIdxCount);
                for (size_t i = 0; i + 2 < primTriIdxCount; i += 3) {
                    const uint32_t a = combined.indices[baseIndexOffset + i + 0] - baseVertex;
                    const uint32_t b = combined.indices[baseIndexOffset + i + 1] - baseVertex;
                    const uint32_t c = combined.indices[baseIndexOffset + i + 2] - baseVertex;
                    combined.indices.push_back(backBase + a);
                    combined.indices.push_back(backBase + c);
                    combined.indices.push_back(backBase + b);
                }
            }

            ++res.primitiveCount;
        }
        const uint32_t spanEnd = static_cast<uint32_t>(combined.vertices.size());
        if (spanEnd > spanStart) {
            std::string effName = nodeName;
            if (effName.empty()) {
                if (const auto* mn = meshObj.get("name"); mn && mn->isString()) effName = mn->asString();
            }
            nodeSpans.push_back({spanStart, spanEnd, std::move(effName)});
        }
    };

    // 11. Traverse glTF scene node hierarchy
    const JsonValue* nodesJson = root.get("nodes");
    auto evalNodeLocalMat = [](const JsonValue& node) -> Mat4 {
        if (const auto* matArr = node.get("matrix"); matArr && matArr->isArray() && matArr->arrVal.size() == 16) {
            Mat4 m;
            for (int i = 0; i < 16; ++i) m.m[i] = matArr->arrVal[static_cast<size_t>(i)].asFloat(m.m[i]);
            return m;
        }
        Vec3 t{0.0f, 0.0f, 0.0f};
        Vec3 s{1.0f, 1.0f, 1.0f};
        Mat4 rot = Mat4::identity();
        if (const auto* tv = node.get("translation"); tv && tv->isArray() && tv->arrVal.size() >= 3) {
            t = {tv->arrVal[0].asFloat(0.0f), tv->arrVal[1].asFloat(0.0f), tv->arrVal[2].asFloat(0.0f)};
        }
        if (const auto* rv = node.get("rotation"); rv && rv->isArray() && rv->arrVal.size() >= 4) {
            rot = mat4FromQuat(rv->arrVal[0].asFloat(0.0f), rv->arrVal[1].asFloat(0.0f),
                               rv->arrVal[2].asFloat(0.0f), rv->arrVal[3].asFloat(1.0f));
        }
        if (const auto* sv = node.get("scale"); sv && sv->isArray() && sv->arrVal.size() >= 3) {
            s = {sv->arrVal[0].asFloat(1.0f), sv->arrVal[1].asFloat(1.0f), sv->arrVal[2].asFloat(1.0f)};
        }
        return Mat4::translate(t) * rot * Mat4::scale(s);
    };

    auto traverseNode = [&](auto&& self, int nodeIdx, const Mat4& parentMat, int depth) -> void {
        if (depth > 64 || !nodesJson || !nodesJson->isArray()) return;
        if (nodeIdx < 0 || static_cast<size_t>(nodeIdx) >= nodesJson->arrVal.size()) return;
        const JsonValue& node = nodesJson->arrVal[static_cast<size_t>(nodeIdx)];
        const Mat4 worldMat = parentMat * evalNodeLocalMat(node);

        const std::string nodeName = (node.get("name") && node.get("name")->isString()) ? node.get("name")->asString() : "";
        if (const auto* mIdx = node.get("mesh"); mIdx && mIdx->isNumber()) {
            appendMesh(mIdx->asInt(-1), worldMat, nodeName);
        }
        if (const auto* children = node.get("children"); children && children->isArray()) {
            for (const auto& ch : children->arrVal) {
                self(self, ch.asInt(-1), worldMat, depth + 1);
            }
        }
    };

    bool traversedScene = false;
    if (nodesJson && nodesJson->isArray() && !nodesJson->arrVal.empty()) {
        const JsonValue* scenesJson = root.get("scenes");
        int sceneIdx = root.get("scene") ? root.get("scene")->asInt(0) : 0;
        if (scenesJson && scenesJson->isArray() && !scenesJson->arrVal.empty()) {
            if (sceneIdx < 0 || static_cast<size_t>(sceneIdx) >= scenesJson->arrVal.size()) sceneIdx = 0;
            const JsonValue& sc = scenesJson->arrVal[static_cast<size_t>(sceneIdx)];
            if (const auto* rootNodes = sc.get("nodes"); rootNodes && rootNodes->isArray()) {
                for (const auto& rn : rootNodes->arrVal) {
                    traverseNode(traverseNode, rn.asInt(-1), Mat4::identity(), 0);
                }
                traversedScene = true;
            }
        }
        if (!traversedScene) {
            // Find unreferenced root nodes
            std::vector<bool> isChild(nodesJson->arrVal.size(), false);
            for (const auto& nd : nodesJson->arrVal) {
                if (const auto* chs = nd.get("children"); chs && chs->isArray()) {
                    for (const auto& c : chs->arrVal) {
                        int ci = c.asInt(-1);
                        if (ci >= 0 && static_cast<size_t>(ci) < isChild.size()) isChild[static_cast<size_t>(ci)] = true;
                    }
                }
            }
            for (size_t i = 0; i < nodesJson->arrVal.size(); ++i) {
                if (!isChild[i]) traverseNode(traverseNode, static_cast<int>(i), Mat4::identity(), 0);
            }
            traversedScene = true;
        }
    }
    if (!traversedScene || combined.vertices.empty()) {
        // Fallback: load all meshes directly at identity
        for (size_t mi = 0; mi < meshesJson->arrVal.size(); ++mi) {
            appendMesh(static_cast<int>(mi), Mat4::identity(), "");
        }
    }

    if (combined.vertices.empty() || combined.indices.empty()) {
        res.error = "GLB produced 0 triangles after parsing.";
        return res;
    }

    // 12. Compute tight AABB, auto-orient along +Z, auto-scale to targetLengthMeters, and ground to yOffsetMeters
    AABB rawBox;
    for (const auto& v : combined.vertices) {
        rawBox.min.x = std::min(rawBox.min.x, v.pos.x);
        rawBox.min.y = std::min(rawBox.min.y, v.pos.y);
        rawBox.min.z = std::min(rawBox.min.z, v.pos.z);
        rawBox.max.x = std::max(rawBox.max.x, v.pos.x);
        rawBox.max.y = std::max(rawBox.max.y, v.pos.y);
        rawBox.max.z = std::max(rawBox.max.z, v.pos.z);
    }
    res.rawExtent = rawBox.max - rawBox.min;

    float yawDeg = extraYawDeg;
    if (autoOrientZ && !hasCustomYaw && res.rawExtent.x > res.rawExtent.z * 1.15f) {
        yawDeg += 90.0f; // Auto-rotate models exported along X axis to face GTIP +Z forward!
    }

    if (std::abs(yawDeg) > 1e-3f) {
        const Mat4 rotY = Mat4::rotateY(yawDeg * DEG2RAD);
        for (auto& v : combined.vertices) {
            v.pos = rotY.transformPoint(v.pos);
            v.normal = normalize(transformDir(rotY, v.normal));
            Vec3 td = normalize(transformDir(rotY, v.tangent.xyz()));
            v.tangent = Vec4{td.x, td.y, td.z, v.tangent.w};
        }
    }

    AABB orientedBox;
    for (const auto& v : combined.vertices) {
        orientedBox.min.x = std::min(orientedBox.min.x, v.pos.x);
        orientedBox.min.y = std::min(orientedBox.min.y, v.pos.y);
        orientedBox.min.z = std::min(orientedBox.min.z, v.pos.z);
        orientedBox.max.x = std::max(orientedBox.max.x, v.pos.x);
        orientedBox.max.y = std::max(orientedBox.max.y, v.pos.y);
        orientedBox.max.z = std::max(orientedBox.max.z, v.pos.z);
    }

    if (targetLengthMeters > 0.0f) {
        const Vec3 ext = orientedBox.max - orientedBox.min;
        const float currentLen = std::max(ext.z, 1e-4f);
        const float scale = (targetLengthMeters / currentLen) * extraScale;
        const float centerX = 0.5f * (orientedBox.min.x + orientedBox.max.x);
        const float centerZ = 0.5f * (orientedBox.min.z + orientedBox.max.z);
        const float minY    = orientedBox.min.y;

        for (auto& v : combined.vertices) {
            v.pos.x = (v.pos.x - centerX) * scale;
            v.pos.y = (v.pos.y - minY) * scale + yOffsetMeters;
            v.pos.z = (v.pos.z - centerZ) * scale;
        }
    } else if (std::abs(extraScale - 1.0f) > 1e-4f || std::abs(yOffsetMeters) > 1e-4f) {
        // Centered parts (e.g., spinning wheels): preserve exact axle origin (0,0,0)!
        for (auto& v : combined.vertices) {
            v.pos.x *= extraScale;
            v.pos.y = v.pos.y * extraScale + yOffsetMeters;
            v.pos.z *= extraScale;
        }
    }

    // 13. Auto-compute mathematically CRACK-FREE smooth GPU animal skinning boneData!
    //     Uses spatial vertex welding across glTF part cuts + connected-component trunk/limb cleanup
    //     + multi-source geodesic Dijkstra distance from every joint seam so weight w(p) == 0.0 identically
    //     on BOTH sides of every joint boundary (zero cracks/tears on legs, neck, tail, trunk, or wings!).
    if (rigMode != GlbRigMode::None && !combined.vertices.empty()) {
        auto startsWithAny = [](const std::string& s, std::initializer_list<const char*> prefixes) -> bool {
            for (const char* p : prefixes) {
                const size_t n = std::strlen(p);
                if (s.size() >= n && s.compare(0, n, p) == 0) return true;
            }
            return false;
        };

        if (rigMode == GlbRigMode::Human) {
            // Canonical 11-Bone T-Pose Human Dual-Bone Smooth Skeletal Weights!
            // T-Pose rest anatomy (1.78m adult, facing +Z, arms outstretched horizontally along +-X at y ~ 1.415m):
            //   0=Pelvis, 1=Torso/Spine, 2=Head,
            //   3=LeftUpperArm (-X), 4=LeftForearm (-X), 5=RightUpperArm (+X), 6=RightForearm (+X),
            //   7=LeftThigh (-X), 8=LeftCalf (-X), 9=RightThigh (+X), 10=RightCalf (+X)
            auto smooth01 = [](float t) -> float {
                t = clampf(t, 0.0f, 1.0f);
                return t * t * (3.0f - 2.0f * t);
            };
            bool isHairLong = false, isHeadwear = false;
            for (const auto& sp : nodeSpans) {
                const std::string nm = toLowerCopy(sp.nodeName);
                if (nm.find("hairlong") != std::string::npos || nm.find("hair_long") != std::string::npos) {
                    isHairLong = true;
                } else if (nm.find("hairshort") != std::string::npos || nm.find("hair_short") != std::string::npos ||
                           nm.find("cap") != std::string::npos) {
                    isHeadwear = true;
                }
            }

            for (auto& v : combined.vertices) {
                const Vec3& p = v.pos;
                const float ax = std::abs(p.x);
                if (isHeadwear) {
                    v.boneData = {2.0f, 1.0f, 2.0f, 0.0f};
                    continue;
                }
                if (isHairLong) {
                    const float wHead = smooth01((p.y - 1.38f) / 0.16f);
                    v.boneData = {2.0f, wHead, 1.0f, 1.0f - wHead};
                    continue;
                }

                // 1. Outstretched Horizontal T-Pose Arms (cleanly separated from torso ribs because y >= 1.24 & |x| >= 0.145!)
                if (p.y >= 1.24f && ax >= 0.145f) {
                    const bool isLeft = (p.x < 0.0f);
                    const float bUpper = isLeft ? 3.0f : 5.0f;
                    const float bFore  = isLeft ? 4.0f : 6.0f;
                    if (ax < 0.215f) {
                        const float wArm = smooth01((ax - 0.145f) / 0.070f);
                        v.boneData = {1.0f, 1.0f - wArm, bUpper, wArm};
                    } else if (ax < 0.420f) {
                        v.boneData = {bUpper, 1.0f, bUpper, 0.0f};
                    } else if (ax < 0.510f) {
                        const float wFore = smooth01((ax - 0.420f) / 0.090f);
                        v.boneData = {bUpper, 1.0f - wFore, bFore, wFore};
                    } else {
                        v.boneData = {bFore, 1.0f, bFore, 0.0f};
                    }
                    continue;
                }

                // 2. Neck & Head (y >= 1.455 & |x| < 0.165)
                if (p.y >= 1.455f) {
                    if (p.y < 1.545f) {
                        const float wHead = smooth01((p.y - 1.455f) / 0.090f);
                        v.boneData = {1.0f, 1.0f - wHead, 2.0f, wHead};
                    } else {
                        v.boneData = {2.0f, 1.0f, 2.0f, 0.0f};
                    }
                    continue;
                }

                // 3. Upper Torso & Ribcage (y in [0.99, 1.455])
                if (p.y >= 0.99f) {
                    v.boneData = {1.0f, 1.0f, 1.0f, 0.0f};
                    continue;
                }

                // 4. Waist Transition (Pelvis 0 <-> Spine 1 across y in [0.89, 0.99])
                if (p.y >= 0.89f) {
                    const float wSpine = smooth01((p.y - 0.89f) / 0.10f);
                    v.boneData = {0.0f, 1.0f - wSpine, 1.0f, wSpine};
                    continue;
                }

                // 5. Pelvis, Hips, Thighs, Knees, Calves & Sneakers (y < 0.89)
                const bool isLeftLeg = (p.x < 0.0f);
                const float bThigh = isLeftLeg ? 7.0f : 9.0f;
                const float bCalf  = isLeftLeg ? 8.0f : 10.0f;
                if (p.y >= 0.77f) {
                    const float yT = smooth01((0.89f - p.y) / 0.12f);
                    const float sideT = smooth01((ax - 0.015f) / 0.055f);
                    const float wThigh = clampf(yT * (0.45f + 0.55f * sideT), 0.0f, 1.0f);
                    v.boneData = {0.0f, 1.0f - wThigh, bThigh, wThigh};
                } else if (p.y >= 0.55f) {
                    v.boneData = {bThigh, 1.0f, bThigh, 0.0f};
                } else if (p.y >= 0.43f) {
                    const float wCalf = smooth01((0.55f - p.y) / 0.12f);
                    v.boneData = {bThigh, 1.0f - wCalf, bCalf, wCalf};
                } else {
                    v.boneData = {bCalf, 1.0f, bCalf, 0.0f};
                }
            }
        } else if (rigMode == GlbRigMode::Fish) {
            float zMin = 1e9f, zMax = -1e9f;
            for (const auto& v : combined.vertices) {
                zMin = std::min(zMin, v.pos.z);
                zMax = std::max(zMax, v.pos.z);
            }
            const float zLen = std::max(zMax - zMin, 0.05f);
            for (auto& v : combined.vertices) {
                const float t = clampf((zMax - v.pos.z) / zLen, 0.0f, 1.0f);
                const float w = clampf(t * std::sqrt(t), 0.0f, 1.0f);
                v.boneData = {0.0f, 0.0f, 0.0f, w};
            }
        } else {
            // A. Spatial-hash weld co-located vertices across glTF cut seams (0.5mm tolerance)
            const size_t numVerts = combined.vertices.size();
            std::vector<uint32_t> vertToWeld(numVerts, 0u);
            std::vector<Vec3> weldPos;
            weldPos.reserve(numVerts);
            struct PosKey {
                int32_t x, y, z;
                bool operator==(const PosKey& o) const { return x == o.x && y == o.y && z == o.z; }
            };
            struct PosKeyHash {
                size_t operator()(const PosKey& k) const {
                    size_t h = static_cast<size_t>(k.x) * 73856093u;
                    h ^= static_cast<size_t>(k.y) * 19349663u;
                    h ^= static_cast<size_t>(k.z) * 83492791u;
                    return h;
                }
            };
            std::unordered_map<PosKey, uint32_t, PosKeyHash> posMap;
            posMap.reserve(numVerts);
            Vec3 allMin{1e9f, 1e9f, 1e9f}, allMax{-1e9f, -1e9f, -1e9f};
            for (size_t vi = 0; vi < numVerts; ++vi) {
                const Vec3& p = combined.vertices[vi].pos;
                allMin.x = std::min(allMin.x, p.x); allMin.y = std::min(allMin.y, p.y); allMin.z = std::min(allMin.z, p.z);
                allMax.x = std::max(allMax.x, p.x); allMax.y = std::max(allMax.y, p.y); allMax.z = std::max(allMax.z, p.z);
                PosKey pk{
                    static_cast<int32_t>(std::lround(p.x * 2000.0f)),
                    static_cast<int32_t>(std::lround(p.y * 2000.0f)),
                    static_cast<int32_t>(std::lround(p.z * 2000.0f))
                };
                auto it = posMap.find(pk);
                if (it == posMap.end()) {
                    const uint32_t wid = static_cast<uint32_t>(weldPos.size());
                    posMap.emplace(pk, wid);
                    weldPos.push_back(p);
                    vertToWeld[vi] = wid;
                } else {
                    vertToWeld[vi] = it->second;
                }
            }
            const size_t numWelds = weldPos.size();
            const Vec3 allSpan{
                std::max(allMax.x - allMin.x, 0.05f),
                std::max(allMax.y - allMin.y, 0.05f),
                std::max(allMax.z - allMin.z, 0.05f)
            };
            const float midX = 0.5f * (allMin.x + allMax.x);

            // B. Build welded triangle-edge adjacency graph (stitched seamlessly across cut seams!)
            std::vector<std::vector<uint32_t>> adj(numWelds);
            for (size_t ti = 0; ti + 2 < combined.indices.size(); ti += 3) {
                const uint32_t w0 = vertToWeld[combined.indices[ti + 0]];
                const uint32_t w1 = vertToWeld[combined.indices[ti + 1]];
                const uint32_t w2 = vertToWeld[combined.indices[ti + 2]];
                auto addEdge = [&](uint32_t a, uint32_t b) {
                    if (a == b) return;
                    adj[a].push_back(b);
                    adj[b].push_back(a);
                };
                addEdge(w0, w1);
                addEdge(w1, w2);
                addEdge(w2, w0);
            }
            for (auto& nb : adj) {
                std::sort(nb.begin(), nb.end());
                nb.erase(std::unique(nb.begin(), nb.end()), nb.end());
            }

            // C. Assign unified part IDs per welded vertex (priority: Body(0) wins shared seam ties,
            //    and hanging front-centerline elephant trunks are cleanly kept on Head(5), NEVER Leg_FL/FR!)
            const int maxParts = (rigMode == GlbRigMode::Dragon) ? 9
                               : ((rigMode == GlbRigMode::Quadruped) ? 7 : 4);
            std::vector<int> weldPart(numWelds, -1);
            for (const auto& sp : nodeSpans) {
                const std::string nm = toLowerCopy(sp.nodeName);
                int pid = 0;
                if (rigMode == GlbRigMode::Dragon) {
                    if      (startsWithAny(nm, {"wing_l"})) pid = 7;
                    else if (startsWithAny(nm, {"wing_r"})) pid = 8;
                    else if (startsWithAny(nm, {"leg_fl"})) pid = 1;
                    else if (startsWithAny(nm, {"leg_fr"})) pid = 2;
                    else if (startsWithAny(nm, {"leg_bl"})) pid = 3;
                    else if (startsWithAny(nm, {"leg_br"})) pid = 4;
                    else if (startsWithAny(nm, {"head", "neck", "jaw", "snout", "eye", "tooth", "horn"})) pid = 5;
                    else if (startsWithAny(nm, {"tail"})) pid = 6;
                    else pid = 0;
                } else if (rigMode == GlbRigMode::Quadruped) {
                    if      (startsWithAny(nm, {"leg_fl", "flip_l"})) pid = 1;
                    else if (startsWithAny(nm, {"leg_fr", "flip_r"})) pid = 2;
                    else if (startsWithAny(nm, {"leg_bl", "foot_l"})) pid = 3;
                    else if (startsWithAny(nm, {"leg_br", "foot_r"})) pid = 4;
                    else if (startsWithAny(nm, {"head", "neck", "mane", "ear", "antler", "trunk", "tusk", "snout", "beak", "collar", "eye", "ossicone"})) pid = 5;
                    else if (startsWithAny(nm, {"tail"})) pid = 6;
                    else pid = 0;
                } else {
                    if      (startsWithAny(nm, {"wing_l"})) pid = 1;
                    else if (startsWithAny(nm, {"wing_r"})) pid = 2;
                    else if (startsWithAny(nm, {"head", "neck", "beak", "ear", "eye"})) pid = 3;
                    else pid = 0;
                }

                for (uint32_t vi = sp.startVert; vi < sp.endVert && vi < numVerts; ++vi) {
                    const uint32_t w = vertToWeld[vi];
                    if (weldPart[w] < 0 || pid == 0) {
                        weldPart[w] = pid;
                    }
                }
            }
            for (size_t w = 0; w < numWelds; ++w) {
                if (weldPart[w] < 0) weldPart[w] = 0;
            }

            if (rigMode == GlbRigMode::Quadruped || rigMode == GlbRigMode::Dragon) {
                // Prevent hanging snouts / elephant trunk tips in front of front legs from being tagged as Leg_FL/FR!
                for (size_t w = 0; w < numWelds; ++w) {
                    if (weldPart[w] == 1 || weldPart[w] == 2) {
                        const Vec3& p = weldPos[w];
                        const float uZ = (p.z - allMin.z) / allSpan.z;
                        if (uZ > 0.78f && std::abs(p.x - midX) < 0.24f * allSpan.x) {
                            weldPart[w] = 5; // Head / Trunk!
                        }
                    }
                }
                // Connected-component cleanup per leg: any detached island (e.g. trunk tip or mane tip)
                // that isn't the primary leg component merges seamlessly into its neighboring part (Head/Body)!
                std::vector<int> vis(numWelds, 0);
                int visitToken = 0;
                for (int legPid = 1; legPid <= 4; ++legPid) {
                    std::vector<std::vector<uint32_t>> comps;
                    ++visitToken;
                    for (uint32_t w = 0; w < static_cast<uint32_t>(numWelds); ++w) {
                        if (weldPart[w] != legPid || vis[w] == visitToken) continue;
                        std::vector<uint32_t> comp;
                        std::vector<uint32_t> stack{w};
                        vis[w] = visitToken;
                        while (!stack.empty()) {
                            uint32_t cur = stack.back();
                            stack.pop_back();
                            comp.push_back(cur);
                            for (uint32_t nb : adj[cur]) {
                                if (weldPart[nb] == legPid && vis[nb] != visitToken) {
                                    vis[nb] = visitToken;
                                    stack.push_back(nb);
                                }
                            }
                        }
                        comps.push_back(std::move(comp));
                    }
                    if (comps.size() <= 1) continue;
                    // Keep the largest component as the real leg; reassign detached islands to their bordering part
                    size_t bestComp = 0;
                    for (size_t ci = 1; ci < comps.size(); ++ci) {
                        if (comps[ci].size() > comps[bestComp].size()) bestComp = ci;
                    }
                    for (size_t ci = 0; ci < comps.size(); ++ci) {
                        if (ci == bestComp) continue;
                        std::array<int, 7> borderCounts{};
                        for (uint32_t u : comps[ci]) {
                            for (uint32_t nb : adj[u]) {
                                const int np = weldPart[nb];
                                if (np != legPid && np >= 0 && np < 7) borderCounts[size_t(np)]++;
                            }
                        }
                        int targetPart = 0;
                        int bestCnt = -1;
                        for (int p = 0; p < 7; ++p) {
                            if (p != legPid && borderCounts[size_t(p)] > bestCnt) {
                                bestCnt = borderCounts[size_t(p)];
                                targetPart = p;
                            }
                        }
                        for (uint32_t u : comps[ci]) weldPart[u] = targetPart;
                    }
                }
            }

            // D. Compute per-part AABBs, seam centroids (exact true joint pivots!), and geodesic distance to joint seams!
            const size_t partCount = static_cast<size_t>(maxParts);
            std::vector<AABB> partBox(partCount);
            std::vector<bool> partHas(partCount, false);
            std::vector<Vec3> seamSum(partCount, Vec3{0.0f, 0.0f, 0.0f});
            std::vector<uint32_t> seamCount(partCount, 0u);
            std::vector<float> distToSeam(numWelds, 1e9f);

            // Min-heap multi-source Dijkstra from every seam vertex (where neighbor has a different weldPart)
            using HeapItem = std::pair<float, uint32_t>;
            std::vector<HeapItem> heap;
            heap.reserve(numWelds * 2);
            auto heapCmp = [](const HeapItem& a, const HeapItem& b) { return a.first > b.first; };

            for (uint32_t w = 0; w < static_cast<uint32_t>(numWelds); ++w) {
                const int pid = weldPart[w];
                const Vec3& p = weldPos[w];
                AABB& b = partBox[size_t(pid)];
                b.min.x = std::min(b.min.x, p.x); b.min.y = std::min(b.min.y, p.y); b.min.z = std::min(b.min.z, p.z);
                b.max.x = std::max(b.max.x, p.x); b.max.y = std::max(b.max.y, p.y); b.max.z = std::max(b.max.z, p.z);
                partHas[size_t(pid)] = true;

                bool onSeam = false;
                for (uint32_t nb : adj[w]) {
                    if (weldPart[nb] != pid) {
                        onSeam = true;
                        break;
                    }
                }
                if (onSeam) {
                    distToSeam[w] = 0.0f;
                    seamSum[size_t(pid)] += p;
                    seamCount[size_t(pid)]++;
                    if (pid > 0) {
                        heap.emplace_back(0.0f, w);
                    }
                }
            }

            std::make_heap(heap.begin(), heap.end(), heapCmp);
            while (!heap.empty()) {
                std::pop_heap(heap.begin(), heap.end(), heapCmp);
                const auto [dCur, u] = heap.back();
                heap.pop_back();
                if (dCur > distToSeam[u] + 1e-6f) continue;
                const int pid = weldPart[u];
                for (uint32_t nb : adj[u]) {
                    if (weldPart[nb] != pid) continue;
                    const float nd = dCur + distance(weldPos[u], weldPos[nb]);
                    if (nd < distToSeam[nb]) {
                        distToSeam[nb] = nd;
                        heap.emplace_back(nd, nb);
                        std::push_heap(heap.begin(), heap.end(), heapCmp);
                    }
                }
            }

            // Compute smooth crack-free boneData per welded vertex and broadcast identically to all seam copies!
            auto smooth01 = [](float t) -> float {
                t = clampf(t, 0.0f, 1.0f);
                return t * t * (3.0f - 2.0f * t);
            };
            std::vector<Vec4> weldBone(numWelds, Vec4{0.0f, 0.0f, 0.0f, 0.0f});

            for (size_t w = 0; w < numWelds; ++w) {
                const int pid = weldPart[w];
                const Vec3& p = weldPos[w];
                if (pid == 0 || !partHas[size_t(pid)]) {
                    weldBone[w] = (rigMode == GlbRigMode::Bird) ? Vec4{0.0f, 0.20f, 0.0f, 0.0f}
                                                                : Vec4{0.0f, 0.0f, 0.0f, 0.0f};
                    continue;
                }

                const AABB& b = partBox[size_t(pid)];
                const float h    = std::max(b.max.y - b.min.y, 0.04f);
                const float lenZ = std::max(b.max.z - b.min.z, 0.04f);
                const float lenX = std::max(b.max.x - b.min.x, 0.04f);
                const bool hasSeam = (seamCount[size_t(pid)] > 0u);
                const Vec3 seamCenter = hasSeam
                    ? (seamSum[size_t(pid)] * (1.0f / static_cast<float>(seamCount[size_t(pid)])))
                    : Vec3{0.5f * (b.min.x + b.max.x), b.max.y, 0.5f * (b.min.z + b.max.z)};

                if (rigMode == GlbRigMode::Quadruped || rigMode == GlbRigMode::Dragon) {
                    if (pid >= 1 && pid <= 4) {
                        const float pivY = hasSeam ? seamCenter.y : (b.max.y - 0.04f * h);
                        const float pivZ = hasSeam ? seamCenter.z : (0.5f * (b.min.z + b.max.z));
                        const float anatW = smooth01((pivY - p.y) / std::max(h * 0.72f, 0.04f));
                        float finalW = anatW;
                        if (hasSeam) {
                            const float blendBand = clampf(h * 0.42f, 0.04f, 6.50f);
                            const float seamW = smooth01(distToSeam[w] / blendBand);
                            finalW = seamW * (0.35f + 0.65f * anatW);
                        }
                        weldBone[w] = {float(pid), pivY, pivZ, clampf(finalW, 0.0f, 1.0f)};
                    } else if (pid == 5) {
                        const float pivY = hasSeam ? seamCenter.y : (b.min.y + 0.14f * h);
                        const float pivZ = hasSeam ? seamCenter.z : (b.min.z + 0.12f * lenZ);
                        const float wz = clampf((p.z - pivZ) / std::max(lenZ * 0.55f, 0.05f), 0.0f, 1.0f);
                        const float wy = clampf(std::abs(p.y - pivY) / std::max(h * 0.55f, 0.06f), 0.0f, 1.0f);
                        const float anatW = smooth01(std::max(wz, wy * 0.85f));
                        float finalW = anatW;
                        if (hasSeam) {
                            const float blendBand = clampf(std::max(h, lenZ) * 0.36f, 0.05f, 6.50f);
                            const float seamW = smooth01(distToSeam[w] / blendBand);
                            finalW = seamW * (0.30f + 0.70f * anatW);
                        }
                        weldBone[w] = {5.0f, pivY, pivZ, clampf(finalW, 0.0f, 1.0f)};
                    } else if (pid == 6) {
                        const float pivY = hasSeam ? seamCenter.y : (b.max.y - 0.10f * h);
                        const float pivZ = hasSeam ? seamCenter.z : b.max.z;
                        const float anatW = smooth01((pivZ - p.z) / std::max(lenZ * 0.80f, 0.05f));
                        float finalW = anatW;
                        if (hasSeam) {
                            const float blendBand = clampf(std::max(h, lenZ) * 0.38f, 0.04f, 6.50f);
                            const float seamW = smooth01(distToSeam[w] / blendBand);
                            finalW = seamW * (0.35f + 0.65f * anatW);
                        }
                        weldBone[w] = {6.0f, pivY, pivZ, clampf(finalW, 0.0f, 1.0f)};
                    } else if (rigMode == GlbRigMode::Dragon && (pid == 7 || pid == 8)) {
                        // Deterministic shoulder pivot & span weight shared IDENTICALLY by opaque wing bones
                        // AND separate translucent wing membranes (zero seam gap across Land/Sea/Air modes!)
                        const float rootX = 1.50f;
                        const float spanX = 5.40f;
                        const float pivY  = 2.55f;
                        const float pivZ  = 0.65f;
                        const float finalW = smooth01((std::abs(p.x) - rootX) / spanX);
                        weldBone[w] = {float(pid), pivY, pivZ, clampf(finalW, 0.0f, 1.0f)};
                    }
                } else {
                    // GlbRigMode::Bird (Seagull, Cave Bat, Pigeon)
                    if (pid == 1 || pid == 2) {
                        const float pivY = hasSeam ? seamCenter.y : (0.5f * (b.min.y + b.max.y));
                        const float pivZ = hasSeam ? seamCenter.z : (0.5f * (b.min.z + b.max.z));
                        const float maxAbsX = std::max(std::abs(b.min.x), std::abs(b.max.x));
                        const float rootX   = hasSeam ? std::abs(seamCenter.x) : 0.055f;
                        const float anatW   = smooth01((std::abs(p.x) - rootX) / std::max(maxAbsX - rootX, 0.08f));
                        float finalW = anatW;
                        if (hasSeam) {
                            const float blendBand = clampf(lenX * 0.35f, 0.03f, 0.25f);
                            const float seamW = smooth01(distToSeam[w] / blendBand);
                            finalW = seamW * (0.30f + 0.70f * anatW);
                        }
                        weldBone[w] = {float(pid), pivY, pivZ, clampf(finalW, 0.0f, 1.0f)};
                    } else if (pid == 3) {
                        const float pivY = hasSeam ? seamCenter.y : (b.min.y + 0.15f * h);
                        const float pivZ = hasSeam ? seamCenter.z : (b.min.z + 0.15f * lenZ);
                        float finalW = 1.0f;
                        if (hasSeam) {
                            const float blendBand = clampf(std::max(h, lenZ) * 0.35f, 0.02f, 0.18f);
                            finalW = smooth01(distToSeam[w] / blendBand);
                        }
                        weldBone[w] = {3.0f, pivY, pivZ, clampf(finalW, 0.0f, 1.0f)};
                    }
                }
            }

            for (size_t vi = 0; vi < numVerts; ++vi) {
                combined.vertices[vi].boneData = weldBone[vertToWeld[vi]];
            }
        }
    }

    res.mesh = std::move(combined);
    res.success = true;
    return res;
}

void GlbLoader::clearRegistry() {
    auto& reg = registry();
    reg.overrides = {};
    reg.albedoLayers.clear();
    reg.normalLayers.clear();
    reg.anyLoaded = false;
}

void GlbLoader::setOverrideFromPack(MeshID id, const GlbVehicleOverrideInfo& info) {
    const size_t idx = static_cast<size_t>(id);
    if (idx >= static_cast<size_t>(MeshID::Count)) return;
    auto& reg = registry();
    reg.overrides[idx] = info;
    if (info.loaded) reg.anyLoaded = true;
}

void GlbLoader::applyVehicleOverrides(std::vector<MeshData>& meshes, std::vector<std::string>* outLogs) {
    clearRegistry();
    auto& reg = registry();

    const std::string dirStr = findVehiclesAssetDir();
    if (dirStr.empty()) {
        if (outLogs) outLogs->push_back("GLB Asset Loader: no assets/vehicles/ directory found (using procedural vehicles).");
        return;
    }

    const std::filesystem::path vehiclesDir(dirStr);
    const auto cfgMap = parseVehiclesCfg(vehiclesDir / "vehicles.cfg");

    uint32_t loadedCount = 0;
    using GlbClock = std::chrono::steady_clock;
    auto glbMs = [](GlbClock::time_point a, GlbClock::time_point b) -> double {
        return std::chrono::duration<double, std::milli>(b - a).count();
    };
    struct GlbTimingEntry {
        std::string name;
        double ms = 0.0;
        uint32_t verts = 0;
        uint32_t tris = 0;
        bool hasTex = false;
    };
    std::vector<GlbTimingEntry> glbTimings;
    double vehiclesTotalMs = 0.0;
    double modelsTotalMs = 0.0;
    const auto tGlbAllStart = GlbClock::now();

    for (const auto& slot : kVehicleSlots) {
        const std::filesystem::path glbPath = vehiclesDir / slot.filename;
        std::error_code ec;
        if (!std::filesystem::exists(glbPath, ec) || !std::filesystem::is_regular_file(glbPath, ec)) {
            continue;
        }

        VehicleCfgOverride cfg{};
        auto it = cfgMap.find(toLowerCopy(slot.filename));
        if (it != cfgMap.end()) cfg = it->second;

        const float yOff = slot.defaultYOffset + cfg.yOffset;
        const bool isWheelSlot = (slot.meshId == MeshID::CarWheel || slot.meshId == MeshID::TruckWheel);
        const auto tFileStart = GlbClock::now();
        GlbLoadResult r = loadGlbFile(glbPath.string(),
                                      slot.targetLength,
                                      yOff,
                                      !isWheelSlot,
                                      cfg.yawDeg,
                                      cfg.scale,
                                      cfg.hasYaw);
        const double fileMs = glbMs(tFileStart, GlbClock::now());
        vehiclesTotalMs += fileMs;
        if (!r.success) {
            if (outLogs) {
                outLogs->push_back("WARNING: GLB load failed for " + glbPath.string() + " -> " + r.error +
                                   " (falling back to procedural " + slot.displayName + ").");
            }
            continue;
        }
        glbTimings.push_back({slot.filename, fileMs,
                              static_cast<uint32_t>(r.mesh.vertices.size()),
                              static_cast<uint32_t>(r.mesh.indices.size() / 3u),
                              r.hasEmbeddedTexture});

        const size_t idx = static_cast<size_t>(slot.meshId);
        if (idx >= meshes.size()) continue;

        meshes[idx] = std::move(r.mesh);

        GlbVehicleOverrideInfo info{};
        info.loaded = true;
        info.hasIntegratedWheels = !cfg.keepProceduralWheels;
        info.useFleetTint = cfg.keepProceduralWheels && !isWheelSlot;
        info.vertexCount = static_cast<uint32_t>(meshes[idx].vertices.size());
        info.triangleCount = static_cast<uint32_t>(meshes[idx].indices.size() / 3u);
        info.sourcePath = glbPath.string();
        info.yawDegApplied = cfg.yawDeg;
        info.scaleApplied = cfg.scale;

        if (r.hasEmbeddedTexture && !r.albedoRoughnessTex.rgba.empty()) {
            info.albedoTextureLayer = static_cast<int32_t>(reg.albedoLayers.size());
            reg.albedoLayers.push_back(std::move(r.albedoRoughnessTex));
            reg.normalLayers.push_back(std::move(r.normalMetalAoTex));
        }

        reg.overrides[idx] = info;
        reg.anyLoaded = true;
        ++loadedCount;

        if (outLogs) {
            std::ostringstream oss;
            oss << "GLB Vehicle Override [" << slot.displayName << "]: loaded " << slot.filename
                << " (" << info.vertexCount << " verts, " << info.triangleCount << " tris, "
                << r.materialCount << " mats, "
                << (info.albedoTextureLayer >= 0
                        ? ("embedded 1024x1024 PBR tex layer " + std::to_string(info.albedoTextureLayer))
                        : "vertex/material colors")
                << ", " << (info.hasIntegratedWheels ? "integrated wheels" : "procedural wheels kept") << ").";
            outLogs->push_back(oss.str());
        }
    }

    // Also scan universal assets/models/models.cfg for Blender-authored props, military/aircraft, weapons, animals, etc.!
    const std::string modelsDirStr = findAssetSubDir("models");
    if (!modelsDirStr.empty()) {
        const std::filesystem::path modelsDir(modelsDirStr);
        std::ifstream mf(modelsDir / "models.cfg");
        if (mf.is_open()) {
            std::string line;
            while (std::getline(mf, line)) {
                const size_t hashPos = line.find('#');
                if (hashPos != std::string::npos) line.resize(hashPos);
                std::istringstream iss(line);
                std::string meshName, filename, fitMode = "none", rigStr = "none";
                float yawDeg = 0.0f, sc = 1.0f, yOff = 0.0f, furStr = 0.0f;
                int tintFlag = 0;
                if (!(iss >> meshName >> filename) || meshName.empty() || filename.empty()) continue;
                iss >> fitMode >> yawDeg >> sc >> yOff >> tintFlag >> rigStr >> furStr;

                GlbRigMode rigMode = GlbRigMode::None;
                const std::string rl = toLowerCopy(rigStr);
                if      (rl == "quadruped") rigMode = GlbRigMode::Quadruped;
                else if (rl == "bird")      rigMode = GlbRigMode::Bird;
                else if (rl == "fish")      rigMode = GlbRigMode::Fish;
                else if (rl == "dragon")    rigMode = GlbRigMode::Dragon;
                else if (rl == "human")     rigMode = GlbRigMode::Human;

                MeshID mid{};
                if (!meshIdFromName(meshName, mid)) continue;
                const size_t idx = static_cast<size_t>(mid);
                if (idx >= meshes.size()) continue;

                const std::filesystem::path glbPath = modelsDir / filename;
                std::error_code ec;
                if (!std::filesystem::exists(glbPath, ec) || !std::filesystem::is_regular_file(glbPath, ec)) {
                    continue;
                }

                // Preserve exact native coordinates & pivots (fitMode=="none") or auto-match original mesh height
                float targetLen = 0.0f;
                bool matchHeight = (toLowerCopy(fitMode) == "height");
                if (toLowerCopy(fitMode) == "length" && !meshes[idx].vertices.empty()) {
                    float zMin = 1e9f, zMax = -1e9f;
                    for (const auto& v : meshes[idx].vertices) {
                        zMin = std::min(zMin, v.pos.z);
                        zMax = std::max(zMax, v.pos.z);
                    }
                    targetLen = std::max(zMax - zMin, 0.1f);
                }

                const auto tModelStart = GlbClock::now();
                GlbLoadResult r = loadGlbFile(glbPath.string(), targetLen, (targetLen > 0.0f) ? yOff : 0.0f,
                                              false, yawDeg, (matchHeight ? 1.0f : sc), true, rigMode);
                const double modelMs = glbMs(tModelStart, GlbClock::now());
                modelsTotalMs += modelMs;
                if (!r.success) {
                    if (outLogs) {
                        outLogs->push_back("WARNING: GLB model load failed for " + glbPath.string() + " -> " + r.error);
                    }
                    continue;
                }
                glbTimings.push_back({filename, modelMs,
                                      static_cast<uint32_t>(r.mesh.vertices.size()),
                                      static_cast<uint32_t>(r.mesh.indices.size() / 3u),
                                      r.hasEmbeddedTexture});

                if (matchHeight && !meshes[idx].vertices.empty() && !r.mesh.vertices.empty()) {
                    float oMinY = 1e9f, oMaxY = -1e9f;
                    for (const auto& v : meshes[idx].vertices) {
                        oMinY = std::min(oMinY, v.pos.y);
                        oMaxY = std::max(oMaxY, v.pos.y);
                    }
                    float gMinY = 1e9f, gMaxY = -1e9f;
                    for (const auto& v : r.mesh.vertices) {
                        gMinY = std::min(gMinY, v.pos.y);
                        gMaxY = std::max(gMaxY, v.pos.y);
                    }
                    const float hScale = (std::max(oMaxY - oMinY, 0.05f) / std::max(gMaxY - gMinY, 0.05f)) * sc;
                    for (auto& v : r.mesh.vertices) {
                        v.pos.x *= hScale;
                        v.pos.y = (v.pos.y - gMinY) * hScale + oMinY + yOff;
                        v.pos.z *= hScale;
                        if (rigMode == GlbRigMode::Quadruped || rigMode == GlbRigMode::Bird) {
                            v.boneData.y = (v.boneData.y - gMinY) * hScale + oMinY + yOff;
                            v.boneData.z *= hScale;
                        }
                    }
                } else if (targetLen <= 0.0f && std::abs(yOff) > 1e-4f) {
                    for (auto& v : r.mesh.vertices) {
                        v.pos.y += yOff;
                        if (rigMode == GlbRigMode::Quadruped || rigMode == GlbRigMode::Bird) {
                            v.boneData.y += yOff;
                        }
                    }
                }

                meshes[idx] = std::move(r.mesh);
                GlbVehicleOverrideInfo info{};
                info.loaded = true;
                info.hasIntegratedWheels = true;
                info.useFleetTint = (tintFlag != 0);
                info.isFurry = (furStr > 0.01f);
                info.furStrength = clampf(furStr, 0.0f, 1.0f);
                info.vertexCount = static_cast<uint32_t>(meshes[idx].vertices.size());
                info.triangleCount = static_cast<uint32_t>(meshes[idx].indices.size() / 3u);
                info.sourcePath = glbPath.string();
                info.yawDegApplied = yawDeg;
                info.scaleApplied = sc;
                if (r.hasEmbeddedTexture && !r.albedoRoughnessTex.rgba.empty()) {
                    info.albedoTextureLayer = static_cast<int32_t>(reg.albedoLayers.size());
                    reg.albedoLayers.push_back(std::move(r.albedoRoughnessTex));
                    reg.normalLayers.push_back(std::move(r.normalMetalAoTex));
                }
                reg.overrides[idx] = info;
                reg.anyLoaded = true;
                ++loadedCount;
                if (outLogs) {
                    std::ostringstream oss;
                    oss << "GLB Model Override [" << meshName << "]: loaded " << filename
                        << " (" << info.vertexCount << " verts, " << info.triangleCount << " tris, "
                        << r.materialCount << " mats, "
                        << (info.albedoTextureLayer >= 0
                                ? ("PBR tex layer " + std::to_string(info.albedoTextureLayer))
                                : "vertex colors") << ").";
                    outLogs->push_back(oss.str());
                }
            }
        }
    }

    if (outLogs && loadedCount > 0) {
        const double totalGlbMs = glbMs(tGlbAllStart, GlbClock::now());
        std::sort(glbTimings.begin(), glbTimings.end(),
                  [](const GlbTimingEntry& a, const GlbTimingEntry& b) { return a.ms > b.ms; });
        char glbProf[384];
        std::snprintf(glbProf, sizeof(glbProf),
                      "[Profile] GlbLoader: %u files loaded in %.1f ms (vehicles=%.1f ms, models=%.1f ms, embeddedPBR=%zu layers)",
                      loadedCount, totalGlbMs, vehiclesTotalMs, modelsTotalMs, reg.albedoLayers.size());
        outLogs->push_back(glbProf);
        std::ostringstream topOss;
        topOss << "[Profile] GlbLoader Top-8 slowest:";
        const size_t showN = std::min<size_t>(8u, glbTimings.size());
        for (size_t i = 0; i < showN; ++i) {
            char item[128];
            std::snprintf(item, sizeof(item), " %s=%.1fms(%utris%s)",
                          glbTimings[i].name.c_str(), glbTimings[i].ms, glbTimings[i].tris,
                          glbTimings[i].hasTex ? ",PBR" : "");
            topOss << item;
            if (i + 1 < showN) topOss << " |";
        }
        outLogs->push_back(topOss.str());
    }

    if (outLogs && loadedCount == 0) {
        outLogs->push_back("GLB Asset Loader ready: drop .glb models into " + vehiclesDir.string() +
                           " (e.g. sports_car.glb, sedan.glb, police_car.glb) to override procedural vehicles.");
    }
}

const GlbVehicleOverrideInfo& GlbLoader::getVehicleOverride(MeshID id) {
    static const GlbVehicleOverrideInfo kEmpty{};
    const size_t idx = static_cast<size_t>(id);
    if (idx >= static_cast<size_t>(MeshID::Count)) return kEmpty;
    return registry().overrides[idx];
}

const std::vector<ProceduralTexture>& GlbLoader::getAssetAlbedoLayers() {
    return registry().albedoLayers;
}

const std::vector<ProceduralTexture>& GlbLoader::getAssetNormalLayers() {
    return registry().normalLayers;
}

bool GlbLoader::hasAnyVehicleOverrides() {
    return registry().anyLoaded;
}

} // namespace gtip
