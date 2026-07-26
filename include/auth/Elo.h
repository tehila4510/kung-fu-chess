#ifndef ELO_H
#define ELO_H

namespace elo {

// Fallbacks when ELO_K / ELO_INITIAL_RATING unset.
constexpr int kDefaultK = 32;
constexpr int kInitialRating = 1200;

int configuredK();
int configuredInitialRating();

double expectedScore(int ratingA, int ratingB);
int updateRating(int ratingA, int ratingB, double scoreA, int k);
// Uses configuredK() from env (fallback kDefaultK).
int updateRating(int ratingA, int ratingB, double scoreA);

}  // namespace elo

#endif
