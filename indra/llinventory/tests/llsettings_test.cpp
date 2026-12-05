// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
/**
 * @file llsettings_test.cpp
 * @brief Environment settings: validation of broken values, keyframe
 *        positions, the sun at 180 degrees and the sky blend
 *        (llinventory cleanup, part 2, owner decisions of 2026-12-05).
 */

#include "linden_common.h"

#include <cmath>
#include <limits>

#include "llsettingsbase.h"
#include "llsettingsdaycycle.h"
#include "llsettingssky.h"
#include "llsettingswater.h"
#include "llquaternion.h"
#include "v3math.h"

#include "../test/lltut.h"

// Defined in llsettingssky.cpp, outside any namespace.
LLQuaternion convert_azimuth_and_altitude_to_quat(F32 azimuth, F32 altitude);

namespace
{
    const F64 NaN = std::numeric_limits<F64>::quiet_NaN();

    F32 quat_length(const LLQuaternion &q)
    {
        return sqrtf(q.mQ[VX] * q.mQ[VX] + q.mQ[VY] * q.mQ[VY] + q.mQ[VZ] * q.mQ[VZ] + q.mQ[VW] * q.mQ[VW]);
    }

    // The smallest concrete sky: only buildClone is left abstract.
    class TestSky : public LLSettingsSky
    {
    public:
        TestSky(const LLSD &data) : LLSettingsSky(data) {}
        ptr_t buildClone() override { return std::make_shared<TestSky>(cloneSettings()); }
    };

    LLSD sky_with_clouds(const LLUUID &cloud_texture, F32 coverage)
    {
        LLSD sky = LLSettingsSky::defaults();
        sky[LLSettingsSky::SETTING_CLOUD_TEXTUREID] = cloud_texture;
        sky[LLSettingsSky::SETTING_CLOUD_SHADOW] = LLSD::Real(coverage);
        return sky;
    }

    LLSD frame(F64 position, const std::string &name)
    {
        LLSD elem;
        elem[LLSettingsDay::SETTING_KEYKFRAME] = LLSD::Real(position);
        elem[LLSettingsDay::SETTING_KEYNAME] = name;
        return elem;
    }

    // The default day with the given tracks.
    LLSD day_with_tracks(const LLSD &water_track, const LLSD &sky_track)
    {
        LLSD day = LLSettingsDay::defaults();
        day[LLSettingsDay::SETTING_TRACKS] = llsd::array(water_track, sky_track);
        return day;
    }
}

namespace tut
{
    struct settings_data
    {
    };
    typedef test_group<settings_data> settings_group;
    typedef settings_group::object settings_object;
    tut::settings_group settings_test_group("LLSettings");

    template<> template<>
    void settings_object::test<1>()
    {
        set_test_name("a NaN in a range-checked real becomes the range minimum");
        LLSettingsBase::Validator validator("value", true, LLSD::TypeReal, LLSettingsBase::Validator::floatRange(0.25f, 4.0f));
        LLSD data;
        data["value"] = NaN;
        ensure("accepted", validator.verify(data, 0));
        ensure_equals("minimum", data["value"].asReal(), 0.25);

        data["value"] = 9.0;
        ensure("in-range check unchanged", validator.verify(data, 0));
        ensure_equals("out of range still clamped", data["value"].asReal(), 4.0);
    }

    template<> template<>
    void settings_object::test<2>()
    {
        set_test_name("a NaN in a range-checked vector becomes the minimum, else the maximum, else 0");
        LLSettingsBase::Validator validator("vec", true, LLSD::TypeArray,
            LLSettingsBase::Validator::vectorMinMax(llsd::array(0.5f, "*", "*"), llsd::array(2.0f, 3.0f, "*")));
        LLSD data;
        data["vec"] = llsd::array(NaN, NaN, NaN);
        ensure("accepted", validator.verify(data, 0));
        ensure_equals("minimum", data["vec"][0].asReal(), 0.5);
        ensure_equals("maximum when only that is bounded", data["vec"][1].asReal(), 3.0);
        ensure_equals("0 when unbounded", data["vec"][2].asReal(), 0.0);
    }

    template<> template<>
    void settings_object::test<3>()
    {
        set_test_name("a non-finite rotation falls back to the identity; a huge one is normalised");
        LLSettingsBase::Validator validator("rot", true, LLSD::TypeArray, &LLSettingsBase::Validator::verifyQuaternionNormal);
        LLSD data;
        data["rot"] = llsd::array(NaN, 0.0, 0.0, 1.0);
        ensure("NaN accepted", validator.verify(data, 0));
        ensure("NaN gives the identity", LLQuaternion(data["rot"]) == LLQuaternion::DEFAULT);

        data["rot"] = llsd::array(0.0, 0.0, 1e300, 1e300);
        ensure("huge accepted", validator.verify(data, 0));
        LLQuaternion huge(data["rot"]);
        ensure_approximately_equals("unit length", quat_length(huge), 1.0f, 16);
        ensure_approximately_equals("same direction z", huge.mQ[VZ], F_SQRT2 / 2.f, 16);
        ensure_approximately_equals("same direction w", huge.mQ[VW], F_SQRT2 / 2.f, 16);
    }

    template<> template<>
    void settings_object::test<4>()
    {
        set_test_name("the sun at azimuth 180 degrees on the horizon points along -X");
        LLQuaternion quat = convert_azimuth_and_altitude_to_quat(F_PI, 0.f);
        ensure_approximately_equals("a rotation, not zero", quat_length(quat), 1.0f, 16);
        LLVector3 dir = LLVector3::x_axis * quat;
        ensure_approximately_equals("x", dir.mV[VX], -1.0f, 16);
        ensure("y", fabsf(dir.mV[VY]) < 1e-5f);
        ensure("z", fabsf(dir.mV[VZ]) < 1e-5f);

        // The neighbours give the same rotation: a half turn about Z.
        LLVector3 near_dir = LLVector3::x_axis * convert_azimuth_and_altitude_to_quat(F_PI - 0.001f, 0.f);
        ensure_approximately_equals("continuous with its neighbour", near_dir.mV[VX], -1.0f, 8);
    }

    template<> template<>
    void settings_object::test<5>()
    {
        set_test_name("a keyframe at 100 % becomes 0 %, a NaN keyframe 0 %");
        LLSD water = llsd::array(frame(1.0, "water:" + LLSettingsBase::DEFAULT_SETTINGS_NAME));
        LLSD sky = llsd::array(frame(NaN, "sky:" + LLSettingsBase::DEFAULT_SETTINGS_NAME),
                               frame(0.5, "sky:" + LLSettingsBase::DEFAULT_SETTINGS_NAME));
        LLSD day = day_with_tracks(water, sky);
        LLSD result = LLSettingsBase::settingValidation(day, LLSettingsDay::validationList());
        ensure("valid", result["success"].asBoolean());
        ensure_equals("100 % moved to 0 %", day[LLSettingsDay::SETTING_TRACKS][0][0][LLSettingsDay::SETTING_KEYKFRAME].asReal(), 0.0);
        ensure_equals("NaN moved to 0 %", day[LLSettingsDay::SETTING_TRACKS][1][0][LLSettingsDay::SETTING_KEYKFRAME].asReal(), 0.0);
        ensure_equals("in range unchanged", day[LLSettingsDay::SETTING_TRACKS][1][1][LLSettingsDay::SETTING_KEYKFRAME].asReal(), 0.5);
    }

    template<> template<>
    void settings_object::test<6>()
    {
        set_test_name("a day whose sky frames are all removed by validation is refused");
        LLSD water = llsd::array(frame(0.0, "water:" + LLSettingsBase::DEFAULT_SETTINGS_NAME));
        LLSD broken_sky;
        broken_sky[LLSettingsDay::SETTING_KEYNAME] = "sky:" + LLSettingsBase::DEFAULT_SETTINGS_NAME; // no position
        LLSD day = day_with_tracks(water, llsd::array(broken_sky));
        LLSD result = LLSettingsBase::settingValidation(day, LLSettingsDay::validationList());
        ensure("refused", !result["success"].asBoolean());
    }

    template<> template<>
    void settings_object::test<7>()
    {
        set_test_name("every layer of a density profile is checked, after a nested list too");
        LLSD sky = LLSettingsSky::defaults();
        LLSD layer = LLSettingsSky::createDensityProfileLayer(0.f, 1.f, -1.f / 8000.f, 0.f, 0.f);
        LLSD out_of_range = LLSettingsSky::createDensityProfileLayer(0.f, 9.f, -1.f / 8000.f, 0.f, 0.f);
        sky[LLSettingsSky::SETTING_RAYLEIGH_CONFIG] = llsd::array(layer, llsd::array(layer), out_of_range);
        LLSettingsBase::settingValidation(sky, LLSettingsSky::validationList());
        ensure_equals("the layer after the nested list is clamped",
            sky[LLSettingsSky::SETTING_RAYLEIGH_CONFIG][2][LLSettingsSky::SETTING_DENSITY_PROFILE_EXP_TERM].asReal(), 2.0);
    }

    template<> template<>
    void settings_object::test<8>()
    {
        set_test_name("cloud coverage is blended once, and fades to 0 towards a sky without clouds");
        const LLUUID clouds("2f7a3e5b-8c1d-4e9f-a6b2-1d3c5e7f9a0b");
        LLSettingsBase::ptr_t end = std::make_shared<TestSky>(sky_with_clouds(clouds, 0.8f));
        TestSky start(sky_with_clouds(clouds, 0.2f));
        start.blend(end, 0.5);
        ensure_approximately_equals("halfway", start.getCloudShadow(), 0.5f, 16);

        LLSettingsBase::ptr_t clear = std::make_shared<TestSky>(sky_with_clouds(LLUUID::null, 0.8f));
        TestSky fading(sky_with_clouds(clouds, 0.2f));
        fading.blend(clear, 1.0);
        ensure_approximately_equals("no clouds at the end", fading.getCloudShadow(), 0.0f, 16);
    }

    template<> template<>
    void settings_object::test<9>()
    {
        set_test_name("the CPU sky colour applies its gamma");
        TestSky sky(LLSettingsSky::defaults());
        LLColor3 corrected = sky.gammaCorrect(LLColor3(0.25f, 0.25f, 0.25f), 2.0f);
        // 1 - (1 - 2 * 0.25)^2
        ensure_approximately_equals("gamma 2", corrected.mV[0], 0.75f, 16);
        LLColor3 linear = sky.gammaCorrect(LLColor3(0.25f, 0.25f, 0.25f), 1.0f);
        ensure_approximately_equals("gamma 1 unchanged", linear.mV[0], 0.5f, 16);
    }

    template<> template<>
    void settings_object::test<10>()
    {
        set_test_name("water keeps its transparent texture through validation");
        const LLUUID texture("6c8b2a1d-3e4f-4a5b-9c7d-0e1f2a3b4c5d");
        LLSD water = LLSettingsWater::defaults();
        water[LLSettingsWater::SETTING_TRANSPARENT_TEXTURE] = texture;
        LLSD result = LLSettingsBase::settingValidation(water, LLSettingsWater::validationList());
        ensure("valid", result["success"].asBoolean());
        ensure_equals("kept", water[LLSettingsWater::SETTING_TRANSPARENT_TEXTURE].asUUID(), texture);

        water[LLSettingsWater::SETTING_TRANSPARENT_TEXTURE] = "not a uuid";
        result = LLSettingsBase::settingValidation(water, LLSettingsWater::validationList());
        ensure("a wrong type is refused", !result["success"].asBoolean());
    }

    template<> template<>
    void settings_object::test<11>()
    {
        set_test_name("a whole number or text where a real is expected is read as a real and clamped");
        LLSettingsBase::Validator validator("value", true, LLSD::TypeReal, LLSettingsBase::Validator::floatRange(0.25f, 4.0f));
        LLSD data;
        data["value"] = LLSD::Integer(2);
        ensure("whole number in range accepted", validator.verify(data, 0));
        ensure("now a real", data["value"].isReal());
        ensure_equals("value unchanged", data["value"].asReal(), 2.0);

        data["value"] = LLSD::Integer(-5);
        ensure("whole number out of range accepted", validator.verify(data, 0));
        ensure_equals("clamped to the minimum", data["value"].asReal(), 0.25);

        data["value"] = "9.5";
        ensure("numeric text accepted", validator.verify(data, 0));
        ensure_equals("clamped to the maximum", data["value"].asReal(), 4.0);

        data["value"] = "fog";
        ensure("other text reads as 0", validator.verify(data, 0));
        ensure_equals("0 clamped to the minimum", data["value"].asReal(), 0.25);

        LLSettingsBase::Validator texture("tex", true, LLSD::TypeUUID);
        data["tex"] = LLSD::Integer(3);
        ensure("other types are still refused", !texture.verify(data, 0));
    }
}
