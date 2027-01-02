#pragma once
#include <string.h>
#include "i18n_generated.h"

namespace I18n
{
    using StrId = I18nData::StrId;
    using LangMeta = I18nData::LangMeta;

    constexpr size_t LANG_COUNT = I18nData::LANG_COUNT;
    constexpr uint8_t DEFAULT_LANG_ID = I18nData::DEFAULT_LANG_ID;
    constexpr const char *DEFAULT_LANG_CODE = I18nData::DEFAULT_LANG_CODE;

    inline int findLangIndex(const char *code)
    {
        if (!code || code[0] == '\0')
            return -1;
        for (size_t i = 0; i < LANG_COUNT; ++i)
        {
            if (strcmp(I18nData::LANGS[i].code, code) == 0)
                return static_cast<int>(i);
        }
        return -1;
    }

    inline bool isSupported(const char *code)
    {
        return findLangIndex(code) >= 0;
    }

    inline uint8_t resolveLangId(const char *code)
    {
        const int idx = findLangIndex(code);
        return (idx >= 0) ? static_cast<uint8_t>(idx) : DEFAULT_LANG_ID;
    }

    inline const LangMeta &langMeta(uint8_t langId)
    {
        return I18nData::LANGS[(langId < LANG_COUNT) ? langId : DEFAULT_LANG_ID];
    }

    inline const char *str(uint8_t langId, StrId id)
    {
        const size_t l = (langId < LANG_COUNT) ? langId : DEFAULT_LANG_ID;
        const size_t s = static_cast<size_t>(id);
        return (s < I18nData::STR_COUNT) ? I18nData::STRINGS[l][s] : "";
    }

    inline const char *str(const char *code, StrId id)
    {
        return str(resolveLangId(code), id);
    }
}