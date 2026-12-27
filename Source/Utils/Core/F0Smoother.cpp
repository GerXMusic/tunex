#include "F0Smoother.h"
#include <algorithm>
#include <cmath>

std::vector<float> F0Smoother::removeOutliers(const std::vector<float>& f0,
                                               float maxJumpRatio)
{
    if (f0.empty())
        return f0;
    
    std::vector<float> cleaned = f0;
    
    for (size_t i = 1; i < f0.size(); ++i)
    {
        if (f0[i] > 0.0f && f0[i - 1] > 0.0f)
        {
            float ratio = f0[i] / f0[i - 1];
            if (ratio > maxJumpRatio || ratio < 1.0f / maxJumpRatio)
            {
                // Outlier detected - use previous value or interpolate
                if (i + 1 < f0.size() && f0[i + 1] > 0.0f)
                {
                    // Interpolate between previous and next
                    cleaned[i] = (f0[i - 1] + f0[i + 1]) / 2.0f;
                }
                else
                {
                    // Use previous value
                    cleaned[i] = f0[i - 1];
                }
            }
        }
    }
    
    return cleaned;
}
