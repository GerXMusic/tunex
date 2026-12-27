#pragma once

#include "../../JuceHeader.h"
#include <vector>

/**
 * F0 outlier removal used by the analysis pipeline.
 */
class F0Smoother
{
public:
    /**
     * Remove outliers from F0 sequence (sudden jumps that are likely errors).
     * @param f0 Input F0 values
     * @param maxJumpRatio Maximum allowed jump ratio (e.g., 1.5 = 50% change)
     * @return Cleaned F0 values
     */
    static std::vector<float> removeOutliers(const std::vector<float>& f0,
                                              float maxJumpRatio = 1.5f);
};
