#pragma once

#include <cstdint>
#include <memory>

#include "CoDXModelTranslator.h"

// Modern Warfare II (2022)'s live readers, over a zone served by Games/IW9/DiskGame.cpp
class GameModernWarfare5
{
public:
    static std::unique_ptr<XAnim_t> ReadXAnim(const CoDAnim_t* Animation);
    static std::unique_ptr<XModel_t> ReadXModel(const CoDModel_t* Model);
    static std::unique_ptr<XImageDDS> ReadXImage(const CoDImage_t* Image);
    static std::unique_ptr<XSound> ReadXSound(const CoDSound_t* Sound);
    static const XMaterial_t ReadXMaterial(uint64_t MaterialPointer);

    static std::unique_ptr<XImageDDS> LoadXImage(const XImage_t& Image);
    static void LoadXModel(const std::unique_ptr<XModel_t>& Model, const XModelLod_t& ModelLOD, const std::unique_ptr<WraithModel>& ResultModel);
    static void LoadXAnim(const std::unique_ptr<XAnim_t>& Anim, std::unique_ptr<WraithAnim>& ResultAnim);

    static void PerformInitialSetup();
};
