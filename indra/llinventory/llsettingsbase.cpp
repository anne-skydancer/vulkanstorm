/**
* @file llsettingsbase.cpp
* @author optional
* @brief A base class for asset based settings groups.
*
* $LicenseInfo:2011&license=viewerlgpl$
* Second Life Viewer Source Code
* Copyright (C) 2017, Linden Research, Inc.
*
* This library is free software; you can redistribute it and/or
* modify it under the terms of the GNU Lesser General Public
* License as published by the Free Software Foundation;
* version 2.1 of the License only.
*
* This library is distributed in the hope that it will be useful,
* but WITHOUT ANY WARRANTY; without even the implied warranty of
* MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
* Lesser General Public License for more details.
*
* You should have received a copy of the GNU Lesser General Public
* License along with this library; if not, write to the Free Software
* Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
*
* Linden Research, Inc., 945 Battery Street, San Francisco, CA  94111  USA
* $/LicenseInfo$
*/

#include "llsettingsbase.h"

#include "llmath.h"
#include "llstring.h"
#include <algorithm>
#include <cmath>

#include "llsdserialize.h"

//=========================================================================
namespace
{
    const LLSettingsBase::TrackPosition BREAK_POINT = 0.5;
}

const LLSettingsBase::TrackPosition LLSettingsBase::INVALID_TRACKPOS(-1.0);
const std::string LLSettingsBase::DEFAULT_SETTINGS_NAME("_default_");

//=========================================================================
std::ostream &operator <<(std::ostream& os, LLSettingsBase &settings)
{
    LLSDSerialize::serialize(settings.getSettings(), os, LLSDSerialize::LLSD_NOTATION);

    return os;
}

//=========================================================================
const std::string LLSettingsBase::SETTING_ID("id");
const std::string LLSettingsBase::SETTING_NAME("name");
const std::string LLSettingsBase::SETTING_HASH("hash");
const std::string LLSettingsBase::SETTING_TYPE("type");
const std::string LLSettingsBase::SETTING_ASSETID("asset_id");
const std::string LLSettingsBase::SETTING_FLAGS("flags");

const U32 LLSettingsBase::FLAG_NOCOPY(0x01 << 0);
const U32 LLSettingsBase::FLAG_NOMOD(0x01 << 1);
const U32 LLSettingsBase::FLAG_NOTRANS(0x01 << 2);
const U32 LLSettingsBase::FLAG_NOSAVE(0x01 << 3);

const U32 LLSettingsBase::Validator::VALIDATION_PARTIAL(0x01 << 0);

//=========================================================================
LLSettingsBase::LLSettingsBase():
    mSettings(LLSD::emptyMap()),
    mDirty(true),
    mLLSDDirty(true),
    mReplaced(false),
    mBlendedFactor(0.0),
    mSettingFlags(0)
{
}

LLSettingsBase::LLSettingsBase(const LLSD& setting) :
    mSettings(setting),
    mLLSDDirty(true),
    mDirty(true),
    mReplaced(false),
    mBlendedFactor(0.0),
    mSettingFlags(0)
{
}

//virtual
void LLSettingsBase::loadValuesFromLLSD()
{
    mLLSDDirty = false;

    mAssetId = mSettings[SETTING_ASSETID].asUUID();
    mSettingId = getValue(SETTING_ID).asUUID();
    mSettingName = getValue(SETTING_NAME).asString();
    if (mSettings.has(SETTING_FLAGS))
    {
        mSettingFlags = (U32)mSettings[SETTING_FLAGS].asInteger();
    }
    else
    {
        mSettingFlags = 0;
    }
}

//virtual
void LLSettingsBase::saveValuesToLLSD()
{
    mLLSDDirty = false;

    mSettings[SETTING_NAME] = mSettingName;
    if (mAssetId.isNull())
    {
        mSettings.erase(SETTING_ASSETID);
    }
    else
    {
        mSettings[SETTING_ASSETID] = mAssetId;
    }
    mSettings[SETTING_FLAGS] = LLSD::Integer(mSettingFlags);
}

void LLSettingsBase::saveValuesIfNeeded()
{
    if (mLLSDDirty)
    {
        saveValuesToLLSD();
    }
}

//=========================================================================
void LLSettingsBase::lerpVector2(LLVector2& a, const LLVector2& b, F32 mix)
{
    a.mV[0] = lerp(a.mV[0], b.mV[0], mix);
    a.mV[1] = lerp(a.mV[1], b.mV[1], mix);
}

void LLSettingsBase::lerpVector3(LLVector3& a, const LLVector3& b, F32 mix)
{
    a.mV[0] = lerp(a.mV[0], b.mV[0], mix);
    a.mV[1] = lerp(a.mV[1], b.mV[1], mix);
    a.mV[2] = lerp(a.mV[2], b.mV[2], mix);
}

void LLSettingsBase::lerpColor(LLColor3& a, const LLColor3& b, F32 mix)
{
    a.mV[0] = lerp(a.mV[0], b.mV[0], mix);
    a.mV[1] = lerp(a.mV[1], b.mV[1], mix);
    a.mV[2] = lerp(a.mV[2], b.mV[2], mix);
}

LLSD LLSettingsBase::combineSDMaps(const LLSD &settings, const LLSD &other)
{
    LLSD newSettings;

    for (LLSD::map_const_iterator it = settings.beginMap(); it != settings.endMap(); ++it)
    {
        std::string key_name = (*it).first;
        LLSD value = (*it).second;

        LLSD::Type setting_type = value.type();
        switch (setting_type)
        {
        case LLSD::TypeMap:
            newSettings[key_name] = combineSDMaps(value, LLSD());
            break;
        case LLSD::TypeArray:
            newSettings[key_name] = LLSD::emptyArray();
            for (LLSD::array_const_iterator ita = value.beginArray(); ita != value.endArray(); ++ita)
            {
                newSettings[key_name].append(*ita);
            }
            break;
        //case LLSD::TypeInteger:
        //case LLSD::TypeReal:
        //case LLSD::TypeBoolean:
        //case LLSD::TypeString:
        //case LLSD::TypeUUID:
        //case LLSD::TypeURI:
        //case LLSD::TypeDate:
        //case LLSD::TypeBinary:
        default:
            newSettings[key_name] = value;
            break;
        }
    }

    if (!other.isUndefined())
    {
        for (LLSD::map_const_iterator it = other.beginMap(); it != other.endMap(); ++it)
        {
            std::string key_name = (*it).first;
            LLSD value = (*it).second;

            LLSD::Type setting_type = value.type();
            switch (setting_type)
            {
            case LLSD::TypeMap:
                newSettings[key_name] = combineSDMaps(value, LLSD());
                break;
            case LLSD::TypeArray:
                newSettings[key_name] = LLSD::emptyArray();
                for (LLSD::array_const_iterator ita = value.beginArray(); ita != value.endArray(); ++ita)
                {
                    newSettings[key_name].append(*ita);
                }
                break;
            //case LLSD::TypeInteger:
            //case LLSD::TypeReal:
            //case LLSD::TypeBoolean:
            //case LLSD::TypeString:
            //case LLSD::TypeUUID:
            //case LLSD::TypeURI:
            //case LLSD::TypeDate:
            //case LLSD::TypeBinary:
            default:
                newSettings[key_name] = value;
                break;
            }
        }
    }

    return newSettings;
}

LLSD LLSettingsBase::interpolateSDMap(const LLSD &settings, const LLSD &other, const parammapping_t& defaults, F64 mix, const stringset_t& skip, const stringset_t& slerps)
{
    LLSD newSettings;

    llassert(mix >= 0.0f && mix <= 1.0f);

    for (LLSD::map_const_iterator it = settings.beginMap(); it != settings.endMap(); ++it)
    {
        std::string key_name = (*it).first;
        LLSD value = (*it).second;

        if (skip.find(key_name) != skip.end())
            continue;

        LLSD other_value;
        if (other.has(key_name))
        {
            other_value = other[key_name];
        }
        else
        {
            parammapping_t::const_iterator def_iter = defaults.find(key_name);
            if (def_iter != defaults.end())
            {
                other_value = def_iter->second.getDefaultValue();
            }
            else if (value.type() == LLSD::TypeMap)
            {
                // interpolate in case there are defaults inside (part of legacy)
                other_value = LLSDMap();
            }
            else
            {
                // The other or defaults does not contain this setting, keep the original value
                // TODO: Should I blend this out instead?
                newSettings[key_name] = value;
                continue;
            }
        }

        newSettings[key_name] = interpolateSDValue(key_name, value, other_value, defaults, mix, skip, slerps);
    }

    // Special handling cases
    // Flags
    if (settings.has(SETTING_FLAGS))
    {
        U32 flags = (U32)settings[SETTING_FLAGS].asInteger();
        if (other.has(SETTING_FLAGS))
            flags |= (U32)other[SETTING_FLAGS].asInteger();

        newSettings[SETTING_FLAGS] = LLSD::Integer(flags);
    }

    // Now add anything that is in other but not in the settings
    for (LLSD::map_const_iterator it = other.beginMap(); it != other.endMap(); ++it)
    {
        std::string key_name = (*it).first;

        if (skip.find(key_name) != skip.end())
            continue;

        if (settings.has(key_name))
            continue;

        parammapping_t::const_iterator def_iter = defaults.find(key_name);
        if (def_iter != defaults.end())
        {
            // Blend against default value
            newSettings[key_name] = interpolateSDValue(key_name, def_iter->second.getDefaultValue(), (*it).second, defaults, mix, skip, slerps);
        }
        else if ((*it).second.type() == LLSD::TypeMap)
        {
            // interpolate in case there are defaults inside (part of legacy)
            newSettings[key_name] = interpolateSDValue(key_name, LLSDMap(), (*it).second, defaults, mix, skip, slerps);
        }
        // else do nothing when no known defaults
        // TODO: Should I blend this out instead?
    }

    // Note: writes variables from skip list, bug?
    for (LLSD::map_const_iterator it = other.beginMap(); it != other.endMap(); ++it)
    {
        // TODO: Should I blend this in instead?
        if (skip.find((*it).first) == skip.end())
            continue;

        if (!settings.has((*it).first))
            continue;

        newSettings[(*it).first] = (*it).second;
    }

    return newSettings;
}

LLSD LLSettingsBase::interpolateSDValue(const std::string& key_name, const LLSD &value, const LLSD &other_value, const parammapping_t& defaults, BlendFactor mix, const stringset_t& skip, const stringset_t& slerps)
{
    LLSD new_value;

    LLSD::Type setting_type = value.type();

    if (other_value.type() != setting_type)
    {
        // The data type mismatched between this and other. The value is still blended by its own
        // type below (a missing number blends towards zero), but issue a warning.
        LL_WARNS("SETTINGS") << "Setting lerp between mismatched types for '" << key_name << "'." << LL_ENDL;
    }

    switch (setting_type)
    {
        case LLSD::TypeInteger:
            // lerp between the two values rounding the result to the nearest integer.
            new_value = LLSD::Integer(llroundf(lerp((F32)value.asReal(), (F32)other_value.asReal(), (F32)mix)));
            break;
        case LLSD::TypeReal:
            // lerp between the two values.
            new_value = LLSD::Real(lerp((F32)value.asReal(), (F32)other_value.asReal(), (F32)mix));
            break;
        case LLSD::TypeMap:
            // deep copy.
            new_value = interpolateSDMap(value, other_value, defaults, mix, skip, slerps);
            break;

        case LLSD::TypeArray:
        {
            LLSD new_array(LLSD::emptyArray());

            if (slerps.find(key_name) != slerps.end())
            {
                LLQuaternion a(value);
                LLQuaternion b(other_value);
                LLQuaternion q = slerp((F32)mix, a, b);
                new_array = q.getValue();
            }
            else
            {
                size_t len = std::max(value.size(), other_value.size());

                for (size_t i = 0; i < len; ++i)
                {
                    new_array[i] = interpolateSDValue(key_name, value[i], other_value[i], defaults, mix, skip, slerps);
                }
            }

            new_value = new_array;
        }

        break;

        case LLSD::TypeUUID:
            new_value = value.asUUID();
            break;

            //      case LLSD::TypeBoolean:
            //      case LLSD::TypeString:
            //      case LLSD::TypeURI:
            //      case LLSD::TypeBinary:
            //      case LLSD::TypeDate:
        default:
            // atomic or unknown data types. Lerping between them does not make sense so switch at the break.
            new_value = (mix > BREAK_POINT) ? other_value : value;
            break;
    }

    return new_value;
}

const LLSettingsBase::stringset_t& LLSettingsBase::getSkipInterpolateKeys() const
{
    static const stringset_t skipSet{ SETTING_FLAGS, SETTING_HASH };
    return skipSet;
}

const LLSettingsBase::parammapping_t& LLSettingsBase::getParameterMap() const
{
    static const parammapping_t noDefaults;
    return noDefaults;
}

const LLSettingsBase::stringset_t& LLSettingsBase::getSlerpKeys() const
{
    static const stringset_t noSlerps;
    return noSlerps;
}

LLSD& LLSettingsBase::getSettings()
{
    saveValuesIfNeeded();
    return mSettings;
}

LLSD LLSettingsBase::cloneSettings()
{
    saveValuesIfNeeded();
    LLSD settings(combineSDMaps(getSettings(), LLSD()));
    if (U32 flags = getFlags())
    {
        settings[SETTING_FLAGS] = LLSD::Integer(flags);
    }
    return settings;
}

size_t LLSettingsBase::getHash()
{   // get a shallow copy of the LLSD filtering out values to not include in the hash
    LLSD hash_settings = llsd_shallow(getSettings(),
        LLSDMap(SETTING_NAME, false)(SETTING_ID, false)(SETTING_HASH, false)("*", true));

    boost::hash<LLSD> hasher;
    return hasher(hash_settings);
}

bool LLSettingsBase::validate()
{
    const validation_list_t& validations = getValidationList();

    if (!mSettings.has(SETTING_TYPE))
    {
        mSettings[SETTING_TYPE] = getSettingsType();
    }

    saveValuesIfNeeded();
    LLSD result = LLSettingsBase::settingValidation(mSettings, validations);
    loadValuesFromLLSD();

    if (result["errors"].size() > 0)
    {
        LL_WARNS("SETTINGS") << "Validation errors: " << result["errors"] << LL_ENDL;
    }
    if (result["warnings"].size() > 0)
    {
        LL_DEBUGS("SETTINGS") << "Validation warnings: " << result["warnings"] << LL_ENDL;
    }

    return result["success"].asBoolean();
}

LLSD LLSettingsBase::settingValidation(LLSD &settings, const validation_list_t &validations, bool partial)
{
    static Validator  validateName(SETTING_NAME, false, LLSD::TypeString, Validator::stringLength(63));
    static Validator  validateId(SETTING_ID, false, LLSD::TypeUUID);
    static Validator  validateHash(SETTING_HASH, false, LLSD::TypeInteger);
    static Validator  validateType(SETTING_TYPE, false, LLSD::TypeString);
    static Validator  validateAssetId(SETTING_ASSETID, false, LLSD::TypeUUID);
    static Validator  validateFlags(SETTING_FLAGS, false, LLSD::TypeInteger);
    stringset_t       validated;
    stringset_t       strip;
    bool              isValid(true);
    LLSD              errors(LLSD::emptyArray());
    LLSD              warnings(LLSD::emptyArray());
    U32               flags(0);

    if (partial)
        flags |= Validator::VALIDATION_PARTIAL;

    // Fields common to all settings.
    if (!validateName.verify(settings, flags))
    {
        errors.append( LLSD::String("Unable to validate 'name'.") );
        isValid = false;
    }
    validated.insert(validateName.getName());

    if (!validateId.verify(settings, flags))
    {
        errors.append( LLSD::String("Unable to validate 'id'.") );
        isValid = false;
    }
    validated.insert(validateId.getName());

    if (!validateHash.verify(settings, flags))
    {
        errors.append( LLSD::String("Unable to validate 'hash'.") );
        isValid = false;
    }
    validated.insert(validateHash.getName());

    if (!validateAssetId.verify(settings, flags))
    {
        errors.append(LLSD::String("Invalid asset Id"));
        isValid = false;
    }
    validated.insert(validateAssetId.getName());

    if (!validateType.verify(settings, flags))
    {
        errors.append( LLSD::String("Unable to validate 'type'.") );
        isValid = false;
    }
    validated.insert(validateType.getName());

    if (!validateFlags.verify(settings, flags))
    {
        errors.append(LLSD::String("Unable to validate 'flags'."));
        isValid = false;
    }
    validated.insert(validateFlags.getName());

    // Fields for specific settings.
    for (const Validator& validation : validations)
    {
        if (!validation.verify(settings, flags))
        {
            std::stringstream errtext;

            errtext << "Settings LLSD fails validation and could not be corrected for '" << validation.getName() << "'!\n";
            errors.append( errtext.str() );
            isValid = false;
        }
        validated.insert(validation.getName());
    }

    // strip extra entries
    for (LLSD::map_const_iterator itm = settings.beginMap(); itm != settings.endMap(); ++itm)
    {
        if (validated.find((*itm).first) == validated.end())
        {
            std::stringstream warntext;

            warntext << "Stripping setting '" << (*itm).first << "'";
            warnings.append( warntext.str() );
            strip.insert((*itm).first);
        }
    }

    for (const std::string& name : strip)
    {
        settings.erase(name);
    }

    return LLSDMap("success", LLSD::Boolean(isValid))
        ("errors", errors)
        ("warnings", warnings);
}

//=========================================================================

bool LLSettingsBase::Validator::verify(LLSD &data, U32 flags) const
{
    if (!data.has(mName) || (data.has(mName) && data[mName].isUndefined()))
    {
        if ((flags & VALIDATION_PARTIAL) != 0) // we are doing a partial validation.  Do no attempt to set a default if missing (or fail even if required)
            return true;

        if (!mDefault.isUndefined())
        {
            data[mName] = mDefault;
            return true;
        }
        if (mRequired)
            LL_WARNS("SETTINGS") << "Missing required setting '" << mName << "' with no default." << LL_ENDL;
        return !mRequired;
    }

    if (data[mName].type() != mType)
    {
        // A whole number or text where a real is expected is read as a real
        // anyway (asReal: text that is not a number reads as 0). Convert it
        // here so that the range check below clamps the value the renderer
        // uses (owner decision 2026-12-05).
        if (mType == LLSD::TypeReal && (data[mName].isInteger() || data[mName].isString()))
        {
            data[mName] = LLSD::Real(data[mName].asReal());
        }
        else
        {
            LL_WARNS("SETTINGS") << "Setting '" << mName << "' is incorrect type." << LL_ENDL;
            return false;
        }
    }

    if (mVerify != nullptr && !mVerify(data[mName], flags))
    {
        LL_WARNS("SETTINGS") << "Setting '" << mName << "' fails validation." << LL_ENDL;
        return false;
    }

    return true;
}

bool LLSettingsBase::Validator::verifyVectorMinMax(LLSD &value, U32, const LLSD& minvals, const LLSD& maxvals)
{
    for (S32 index = 0; index < value.size(); ++index)
    {
        // A NaN passes every comparison below: replace it with the range
        // minimum (the maximum when only that is bounded, 0 when neither is).
        if (std::isnan(value[index].asReal()))
        {
            if (minvals[index].asString() != "*")
                value[index] = minvals[index].asReal();
            else if (maxvals[index].asString() != "*")
                value[index] = maxvals[index].asReal();
            else
                value[index] = LLSD::Real(0.0);
        }
        if (minvals[index].asString() != "*")
        {
            if (minvals[index].asReal() > value[index].asReal())
            {
                value[index] = minvals[index].asReal();
            }
        }
        if (maxvals[index].asString() != "*")
        {
            if (maxvals[index].asReal() < value[index].asReal())
            {
                value[index] = maxvals[index].asReal();
            }
        }
    }

    return true;
}

bool LLSettingsBase::Validator::verifyQuaternionNormal(LLSD &value, U32)
{
    if (value.size() != 4)
        return false;

    // The components are F64 in LLSD. A non-finite one cannot be normalised:
    // fall back to the default (identity) rotation. Finite components whose
    // length overflows F32 are scaled down in F64 first, so that the F32
    // normalisation below cannot produce a zero or NaN rotation.
    F64 length2 = 0.0;
    for (S32 index = 0; index < 4; ++index)
    {
        const F64 component = value[index].asReal();
        if (!std::isfinite(component))
        {
            value = LLQuaternion::DEFAULT.getValue();
            return true;
        }
        length2 += component * component;
    }
    if (!std::isfinite(length2) || length2 > (F64)F32_MAX)
    {
        // length2 itself may overflow F64: scale by the largest component.
        F64 largest = 0.0;
        for (S32 index = 0; index < 4; ++index)
        {
            largest = llmax(largest, std::fabs(value[index].asReal()));
        }
        for (S32 index = 0; index < 4; ++index)
        {
            value[index] = value[index].asReal() / largest;
        }
    }

    LLQuaternion quat(value);

    if (is_approx_equal(quat.normalize(), 1.0f))
        return true;

    LLSD newquat = quat.getValue();
    for (S32 index = 0; index < 4; ++index)
    {
        value[index] = newquat[index];
    }
    return true;
}

bool LLSettingsBase::Validator::verifyFloatRange(LLSD &value, U32, const LLSD& range)
{
    F64 real = value.asReal();

    // A NaN passes llclamp unchanged: replace it with the range minimum.
    if (std::isnan(real))
    {
        value = range[0];
        return true;
    }

    F64 clampedval = llclamp(LLSD::Real(real), range[0].asReal(), range[1].asReal());

    // llclamp returns the value unchanged when it is in range
    if (clampedval == real)
        return true;

    value = LLSD::Real(clampedval);
    return true;
}

bool LLSettingsBase::Validator::verifyStringLength(LLSD &value, U32, S32 length)
{
    std::string sval = value.asString();

    if (!sval.empty())
    {
        sval = utf8str_truncate(sval, length);
        value = LLSD::String(sval);
    }
    return true;
}

LLSettingsBase::Validator::verify_pr LLSettingsBase::Validator::vectorMinMax(LLSD minvals, LLSD maxvals)
{
    return [minvals = std::move(minvals), maxvals = std::move(maxvals)](LLSD& value, U32 flags)
    {
        return verifyVectorMinMax(value, flags, minvals, maxvals);
    };
}

LLSettingsBase::Validator::verify_pr LLSettingsBase::Validator::floatRange(F32 min, F32 max)
{
    return [range = llsd::array(min, max)](LLSD& value, U32 flags)
    {
        return verifyFloatRange(value, flags, range);
    };
}

LLSettingsBase::Validator::verify_pr LLSettingsBase::Validator::stringLength(S32 length)
{
    return [length](LLSD& value, U32 flags)
    {
        return verifyStringLength(value, flags, length);
    };
}

//=========================================================================
void LLSettingsBlender::update(const LLSettingsBase::BlendFactor& blendf)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_ENVIRONMENT;
    F64 res = setBlendFactor(blendf);
    llassert(res >= 0.0 && res <= 1.0);
    (void)res;
    // <FS:Beq> FIRE-34805 another issue with missing EEP on or shortly after login.
    // Ideally we'll find the true fix at a higher level. But for now fix the symptom.
    // mTarget->update();
    if(mTarget) 
    {
        mTarget->update();
    }
    // </FS:Beq>
}

F64 LLSettingsBlender::setBlendFactor(const LLSettingsBase::BlendFactor& blendf_in)
{
    LLSettingsBase::TrackPosition blendf = (F32)blendf_in;
    llassert(!isnan(blendf));
    if (blendf >= 1.0)
    {
        triggerComplete();
    }
    blendf = llclamp(blendf, 0.0f, 1.0f);

    if (mTarget)
    {
        if (mInitial && mFinal)
        {
            mTarget->replaceSettings(mInitial);
            mTarget->blend(mFinal, blendf);
        }
    }
    else
    {
        LL_WARNS("SETTINGS") << "No target for settings blender." << LL_ENDL;
    }

    return blendf;
}

void LLSettingsBlender::triggerComplete()
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_ENVIRONMENT;
    LLSettingsBlender::ptr_t hold = shared_from_this();   // prevents this from deleting too soon
    if (mTarget)
    {
        mTarget->replaceSettings(mFinal);
        mTarget->update();
    }
    mOnFinished(hold);
}

//-------------------------------------------------------------------------
const LLSettingsBase::BlendFactor LLSettingsBlenderTimeDelta::MIN_BLEND_DELTA(FLT_EPSILON);

LLSettingsBase::BlendFactor LLSettingsBlenderTimeDelta::calculateBlend(const LLSettingsBase::TrackPosition& spanpos, const LLSettingsBase::TrackPosition& spanlen) const
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_ENVIRONMENT;
    // A zero-length span (two keyframes at the same instant) blends to 0, not NaN.
    if (spanlen <= 0.0f)
    {
        return LLSettingsBase::BlendFactor(0.0);
    }
    return LLSettingsBase::BlendFactor(fmod((F64)spanpos, (F64)spanlen) / (F64)spanlen);
}

bool LLSettingsBlenderTimeDelta::applyTimeDelta(const LLSettingsBase::Seconds& timedelta)
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_ENVIRONMENT;
    mTimeSpent += timedelta;

    // The end test and the blend use the same F64 value. Rounding the time to
    // F32 for the blend could reach the span length while the test still saw
    // it as shorter; the wrap in calculateBlend then gave 0 and showed the
    // previous keyframe for one frame.
    const F64 time_spent = mTimeSpent.value();
    if (time_spent >= (F64)mBlendSpan)
    {
        triggerComplete();
        return false;
    }

    LLSettingsBase::BlendFactor blendf = time_spent / (F64)mBlendSpan;

    if (fabs(mLastBlendF - blendf) < mBlendFMinDelta)
    {
        return false;
    }

    mLastBlendF = blendf;
    update(blendf);
    return true;
}
