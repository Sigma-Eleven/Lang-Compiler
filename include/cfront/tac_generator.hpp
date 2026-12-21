#pragma once

#include "cfront/semantic_model.hpp"
#include "cfront/tac_types.hpp"

namespace cfront
{

class TacGenerator
{
public:
    TacGenerationResult generate(
        const TranslationUnit &unit, const SemanticModel &model) const;
};

}
