#pragma once

#include "NrdGpuApi.h"
#include <array>
#include <cmath>
#include <cstring>
#include <stdexcept>

struct ViewSnapshot {
    std::array<unsigned char,0xa70> uniform{};
    uintptr_t state = 0;
    int rect[4]{};

    template<class T> T Read(size_t offset) const {
        T value;
        std::memcpy(&value,uniform.data()+offset,sizeof(value));
        return value;
    }
};

class ViewHistory {
public:
    NrdGpuFrame Build(const ViewSnapshot& view, uint32_t width, uint32_t height, NrdGpuFrame frame) {
        if (!width || !height || width > 16384 || height > 16384 || view.rect[0] < 0 || view.rect[1] < 0 ||
            view.rect[2] > static_cast<int>(width) || view.rect[3] > static_cast<int>(height) ||
            view.rect[2] <= view.rect[0] || view.rect[3] <= view.rect[1])
            throw std::runtime_error("Unsupported Subnautica 2 viewport");

        // FViewUniformShaderParameters, CL 138154. Keep camera-relative Unreal
        // positions anchored to the first view of each NRD history.
        const auto frameIndex = view.Read<uint32_t>(2652);
        const bool cameraCut = view.Read<uint32_t>(2668) != 0;
        const bool reset = !valid || frameIndex != previous.common.frameIndex + 1 || cameraCut ||
            frame.resetGeneration != previous.resetGeneration ||
            previous.rectOrigin[0] != static_cast<uint32_t>(view.rect[0]) ||
            previous.rectOrigin[1] != static_cast<uint32_t>(view.rect[1]);
        frame.exposure = view.Read<float>(2504);
        if (!std::isfinite(frame.exposure) || frame.exposure <= 0)
            throw std::runtime_error("Invalid Subnautica 2 pre-exposure");

        auto& common = frame.common;
        std::memcpy(common.worldToViewMatrix,view.uniform.data()+192,64);
        std::memcpy(common.viewToClipMatrix,view.uniform.data()+512,64);
        if (std::abs(common.viewToClipMatrix[11]-1) > 0.01f || std::abs(common.viewToClipMatrix[15]) > 0.01f)
            throw std::runtime_error("Only perspective Subnautica 2 views are supported");

        double translation[3];
        for (size_t axis=0; axis<3; ++axis) {
            const auto offset = axis * sizeof(float);
            translation[axis] = double(view.Read<float>(1344+offset)) + view.Read<float>(1360+offset);
            if (reset) anchor[axis] = -translation[axis];
        }
        for (size_t col=0; col<3; ++col) {
            double centimetres = common.worldToViewMatrix[12+col];
            for (size_t row=0; row<3; ++row)
                centimetres += (anchor[row]+translation[row]) * common.worldToViewMatrix[row*4+col];
            common.worldToViewMatrix[12+col] = static_cast<float>(centimetres * 0.01);
        }
        common.viewToClipMatrix[14] *= 0.01f;
        frame.range = 10000000;
        common.denoisingRange = frame.range * 0.01f;
        std::memcpy(frame.invDeviceZ,view.uniform.data()+1248,16);
        std::memcpy(frame.clipToPrevClip,view.uniform.data()+2176,64);

        const uint32_t extent[] = {width,height};
        const float jitterScale[] = {0.5f,-0.5f};
        for (size_t axis=0; axis<2; ++axis) {
            frame.resourceSize[axis] = extent[axis];
            frame.rectOrigin[axis] = view.rect[axis];
            frame.rectSize[axis] = view.rect[axis+2] - view.rect[axis];
            common.resourceSize[axis] = static_cast<uint16_t>(frame.resourceSize[axis]);
            common.rectSize[axis] = static_cast<uint16_t>(frame.rectSize[axis]);
            common.inputRectOrigin[axis] = common.outputRectOrigin[axis] = frame.rectOrigin[axis];
            frame.currentJitterNdc[axis] = view.Read<float>(2304+axis*sizeof(float));
            common.cameraJitter[axis] = frame.currentJitterNdc[axis] * frame.rectSize[axis] * jitterScale[axis];
            frame.previousJitterNdc[axis] = reset ? frame.currentJitterNdc[axis] : previous.currentJitterNdc[axis];
            common.cameraJitterPrev[axis] = reset ? common.cameraJitter[axis] : previous.common.cameraJitter[axis];
            common.resourceSizePrev[axis] = reset ? common.resourceSize[axis] : previous.common.resourceSize[axis];
            common.rectSizePrev[axis] = reset ? common.rectSize[axis] : previous.common.rectSize[axis];
        }

        std::memcpy(common.worldToViewMatrixPrev,reset ? common.worldToViewMatrix : previous.common.worldToViewMatrix,64);
        std::memcpy(common.viewToClipMatrixPrev,reset ? common.viewToClipMatrix : previous.common.viewToClipMatrix,64);
        common.frameIndex = frameIndex;
        common.accumulationMode = reset ? nrd::AccumulationMode::CLEAR_AND_RESTART : nrd::AccumulationMode::CONTINUE;
        return frame;
    }

    void Commit(const NrdGpuFrame& frame) {
        previous = frame;
        valid = true;
    }

private:
    bool valid = false;
    double anchor[3]{};
    NrdGpuFrame previous{};
};
