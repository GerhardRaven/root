// @(#)root/minuit2:$Id$
// Authors: M. Winkler, F. James, L. Moneta, A. Zsenei   2003-2005

/**********************************************************************
 *                                                                    *
 * Copyright (c) 2005 LCG ROOT Math team,  CERN/PH-SFT                *
 *                                                                    *
 **********************************************************************/

#include "Minuit2/MnFunctionCross.h"
#include "Minuit2/FunctionMinimum.h"
#include "Minuit2/MnMigrad.h"
#include "Minuit2/FCNBase.h"
#include "Minuit2/MnCross.h"
#include "Minuit2/MnPrint.h"

#include <algorithm>
#include <cmath>
#include <optional>

namespace ROOT {

namespace Minuit2 {

MnCross MnFunctionCross::operator()(std::span<const unsigned int> par, std::span<const double> pmid,
                                    std::span<const double> pdir, double tlr, unsigned int maxcalls) const
{
   // Profile along pmid + a * pdir. For MINOS, a = -1 is the minimum
   // and a = 0 is the first estimate from the parabolic error.
   MnPrint print("MnFunctionCross");
   const double up = fFCN.Up();
   constexpr double tolerance = 0.01;
   const double fTolerance = tolerance * up;
   const double migradTolerance = 0.5 * tlr;

   constexpr double maxRange = 100.;
   double limit = maxRange;
   for (unsigned int i = 0; i < par.size(); ++i) {
      const auto &parameter = fState.Parameter(par[i]);
      const double step = pdir[i];
      double distance;
      if (step > 0. && parameter.HasUpperLimit())
         distance = parameter.UpperLimit() - pmid[i];
      else if (step < 0. && parameter.HasLowerLimit())
         distance = pmid[i] - parameter.LowerLimit();
      else
         continue;
      if (distance / maxRange < std::abs(step))
         limit = std::min(limit, distance / std::abs(step));
   }

   // Two different scan coordinates can round to the same fixed parameters.
   auto distinct = [&](double a, double b) {
      for (unsigned int i = 0; i < par.size(); ++i)
         if (pmid[i] + a * pdir[i] != pmid[i] + b * pdir[i])
            return true;
      return false;
   };

   struct Point {
      double a;
      double residual;
      bool rechecked = false;
   };
   std::optional<Point> below, above;
   MnMigrad migrad(fFCN, fState, fStrategy.NextLower());
   unsigned int nfcn = 0;
   double a = 0.;
   for (unsigned int iteration = 0; iteration < 30; ++iteration) {
      for (unsigned int i = 0; i < par.size(); ++i)
         migrad.State().SetValue(par[i], pmid[i] + a * pdir[i]);

      const auto minimum = migrad(maxcalls, migradTolerance);
      nfcn += minimum.NFcn();
      print.Info("Profile at", a, MnPrint::Oneline(minimum));
      const double delta = minimum.Fval() - fFval;
      if (delta < -fTolerance)
         return MnCross(minimum.UserState(), nfcn, MnCross::CrossNewMin());
      if (minimum.HasReachedCallLimit())
         return MnCross(minimum.UserState(), nfcn, MnCross::CrossFcnLimit());
      if (!minimum.IsValid() || !std::isfinite(delta))
         break;

      const double residual = delta - up;
      if (a == limit && residual < 0. && limit < maxRange)
         return MnCross(minimum.UserState(), nfcn, MnCross::CrossParLimit());

      if (residual == 0.)
         return MnCross(a, minimum.UserState(), nfcn);

      auto &endpoint = residual < 0. ? below : above;
      const auto previous = endpoint;
      if (above && a == above->a) {
         if (residual < 0.) {
            above.reset(); // Resume extrapolation from the two inner points.
            below = Point{a, residual};
         } else {
            above->residual = std::min(above->residual, residual);
         }
      } else {
         endpoint = Point{a, residual};
      }
      // Check both tolerances at the evaluated point, not at a prediction
      // for which we have no corresponding nuisance-parameter state.
      const double aTolerance = tolerance * std::max(1., std::abs(a));
      auto converged = [&](double prediction) {
         return std::abs(residual) < fTolerance && std::abs(prediction - a) < aTolerance;
      };
      double next;
      if (below && above) {
         // Interpolate residuals in local coordinates. Fall back to the
         // midpoint if the proposed point rounds to a bracket endpoint.
         const double width = above->a - below->a;
         if (!(width > 0.))
            break;
         const double fraction = -below->residual / (above->residual - below->residual);
         if (converged(below->a + width * fraction))
            return MnCross(a, minimum.UserState(), nfcn);
         // A narrow bracket with a large FCN gap can straddle two different
         // nuisance minima. Continue the inner solution to the outer point
         // once before refining further. Count this as a normal scan step.
         if (residual < -fTolerance && width < aTolerance && !above->rechecked) {
            above->rechecked = true;
            a = above->a;
            continue;
         }
         // Discard at least a quarter of the bracket on each iteration.
         next = below->a + width * std::clamp(fraction, 0.25, 0.75);
         auto interior = [&](double t) {
            return below->a < t && t < above->a && distinct(t, below->a) && distinct(t, above->a);
         };
         if (!interior(next))
            next = below->a + 0.5 * width;
         if (!interior(next))
            break;
      } else {
         if (!previous) {
            next = std::clamp(std::sqrt(up / std::max(delta, 0.1 * up)) - 1., -0.5, 1.);
         } else {
            // Extrapolate only on a rising profile. Otherwise keep looking
            // for the outward crossing, including across flat sections.
            const double change = residual - previous->residual;
            if (change != 0. && (a > previous->a) == (change > 0.))
               next = a - residual / change * (a - previous->a);
            else
               next = a + 0.2 * iteration;
         }
         if (converged(next))
            return MnCross(a, minimum.UserState(), nfcn);
         next = std::min(limit, std::clamp(next, std::max(-1., a - 1.), a + 1.));
         if (!std::isfinite(next) || !distinct(next, a))
            break;
      }
      a = next;
   }
   print.Warn("Could not resolve the profile crossing");
   return MnCross(fState, nfcn);
}

} // namespace Minuit2

} // namespace ROOT
