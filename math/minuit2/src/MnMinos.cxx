// @(#)root/minuit2:$Id$
// Authors: M. Winkler, F. James, L. Moneta, A. Zsenei   2003-2005

/**********************************************************************
 *                                                                    *
 * Copyright (c) 2005 LCG ROOT Math team,  CERN/PH-SFT                *
 *                                                                    *
 **********************************************************************/

#include "Minuit2/MnMinos.h"
#include "Minuit2/FunctionMinimum.h"
#include "Minuit2/FCNBase.h"
#include "Minuit2/MnFunctionCross.h"
#include "Minuit2/MnCross.h"
#include "Minuit2/MinosError.h"
#include "Minuit2/MnPrint.h"
#include "Minuit2/MnMigrad.h"
#include "Minuit2/MnSimplex.h"

#include <algorithm>
#include <cmath>
#include <optional>

namespace ROOT {

namespace Minuit2 {

namespace {

constexpr double profileTolerance = 0.01;

// Keep the candidate set independent of the order in which restarts are tried.
std::optional<MnCross> ValidateProfile(const FCNBase &fcn, const MnStrategy &strategy,
                                       const MnUserParameterState &reference, MnUserParameterState &best,
                                       const MnUserParameterState &cold, double tolerance, unsigned int maxcalls,
                                       unsigned int &nfcn)
{
   struct Start {
      unsigned int index;
      double value;
      double score;
   };
   std::vector<Start> starts;
   unsigned int failed = 0;
   MnUserParameterState anchor(best.Parameters()); // Discard the local covariance, not the limits or fixed parameters.
   auto values = anchor.Params();
   auto rescaled = anchor;
   bool plateau = false;
   for (unsigned int k = 0; k < anchor.VariableParameters(); ++k) {
      const auto i = anchor.ExtOfInt(k);
      const auto &p = anchor.Parameter(i);
      const double step = reference.Error(i);
      unsigned flat = 0;
      anchor.SetError(i, step);
      rescaled.SetError(i, cold.Error(i));
      for (double x : {p.Value() - step, reference.Value(i), p.Value() + step}) {
         if (x == values[i] || !std::isfinite(x) || (p.HasLowerLimit() && x < p.LowerLimit()) ||
             (p.HasUpperLimit() && x > p.UpperLimit()))
            continue;
         if (!starts.empty() && starts.back().index == i && starts.back().value == x)
            continue;
         if (nfcn >= maxcalls)
            return MnCross(best, nfcn, MnCross::CrossFcnLimit());
         values[i] = x;
         const double score = fcn(values);
         if (x != reference.Value(i) && std::abs(score - best.Fval()) < profileTolerance * fcn.Up())
            ++flat;
         ++nfcn;
         values[i] = p.Value();
         if (std::isfinite(score))
            starts.push_back({i, x, score});
         else
            ++failed;
      }
      // When both one-error probes are flat at the requested accuracy,
      // a local curvature estimate can produce enormous trial steps.
      if (flat == 2)
         plateau = true;
   }
   std::stable_sort(starts.begin(), starts.end(), [](const Start &a, const Start &b) { return a.score < b.score; });

   MnPrint print("MinosProfileValidation");
   // Keep the ranked coordinate fixed at its candidate value when constructing
   // each start. Only the nuisance seeds, step scales and solver change.
   struct Attempt {
      const MnUserParameterState &seed;
      const MnStrategy &strategy;
      bool simplex;
   };
   const MnStrategy standard(1);
   const Attempt attempts[] = {
      {anchor, strategy, plateau}, {rescaled, standard, false}, {cold, strategy, false}, {cold, strategy, true}};
   for (const auto &start : starts) {
      bool converged = false;
      for (const auto &attempt : attempts) {
         if (nfcn >= maxcalls)
            return MnCross(best, nfcn, MnCross::CrossFcnLimit());
         auto seed = attempt.seed;
         seed.SetValue(start.index, start.value);
         const auto result =
            attempt.simplex
               ? MnSimplex(fcn, seed, attempt.strategy)(maxcalls - nfcn, std::min(tolerance, profileTolerance / 10.))
               : MnMigrad(fcn, seed, attempt.strategy)(maxcalls - nfcn, tolerance);
         nfcn += result.NFcn();
         if (result.HasReachedCallLimit() || nfcn > maxcalls)
            return MnCross(best, nfcn, MnCross::CrossFcnLimit());
         if (!result.IsValid() || !std::isfinite(result.Fval()))
            continue;
         if (result.Fval() < best.Fval())
            best = result.UserState();
         converged = true;
         break;
      }
      if (!converged)
         ++failed;
      // Ranking is not a veto: even uphill starts can cross a barrier.
      if (best.Fval() - reference.Fval() < fcn.Up()) {
         print.Info("Restart of", anchor.Name(start.index), "invalidated crossing, FCN =", best.Fval());
         return {};
      }
   }
   if (failed) {
      print.Warn(failed, "profile starts could not be validated");
      return MnCross(best, nfcn);
   }
   print.Debug("Checked", starts.size(), "starts, FCN =", best.Fval());
   return {};
}

MnCross ValidatedCrossing(const FCNBase &fcn, const MnStrategy &strategy, const MnUserParameterState &reference,
                          const MnUserTransformation &initial, unsigned int par, double step, double tolerance,
                          unsigned int maxcalls)
{
   MnPrint print("MinosProfileValidation");
   const double up = fcn.Up();
   const double origin = reference.Value(par);
   const auto &p = reference.Parameter(par);
   const bool bounded = step > 0 ? p.HasUpperLimit() : p.HasLowerLimit();
   const double bound = step > 0 ? p.UpperLimit() : p.LowerLimit();
   unsigned int nfcn = 0;
   MnUserParameterState inner = reference;
   inner.Fix(par);
   MnUserParameterState cold(inner.Parameters());
   for (unsigned k = 0; k < cold.VariableParameters(); ++k) {
      const auto i = cold.ExtOfInt(k);
      cold.SetValue(i, initial.Value(i));
      cold.SetError(i, initial.Error(i));
   }
   if (!std::isfinite(step) || step == 0.)
      return MnCross(inner, nfcn);

   // Work in units of the signed (possibly truncated) parabolic error.
   // Always approach a trial from the best known inner solution.
   double lo = 0., hi = 0., upperResidual = 0.;
   bool bracketed = false, recheck = false;
   constexpr double spacing = 1. / 8.;
   while (nfcn < maxcalls) {
      double a = lo + spacing;
      if (recheck) {
         a = hi;
         bracketed = false;
         recheck = false;
      } else if (bracketed) {
         const double lowerResidual = (inner.Fval() - reference.Fval()) - up;
         const double fraction = -lowerResidual / (upperResidual - lowerResidual);
         a = lo + (hi - lo) * std::clamp(fraction, 0.25, 0.75);
      }
      double x = origin + a * step;
      if (bounded && (step > 0 ? x >= bound : x <= bound)) {
         x = bound;
         a = (x - origin) / step;
      }
      if (!std::isfinite(x) || x == inner.Value(par))
         break;
      MnMigrad fit(fcn, inner, strategy);
      fit.State().SetValue(par, x);
      const auto result = fit(maxcalls - nfcn, tolerance);
      nfcn += result.NFcn();
      if (result.HasReachedCallLimit() || nfcn > maxcalls)
         return MnCross(result.UserState(), nfcn, MnCross::CrossFcnLimit());
      auto state = result.UserState();
      auto residual = [&] { return (state.Fval() - reference.Fval()) - up; };
      const bool valid = result.IsValid() && std::isfinite(result.Fval());
      if (!valid || (residual() >= 0. && residual() < profileTolerance * up)) {
         if (nfcn >= maxcalls)
            return MnCross(state, nfcn, MnCross::CrossFcnLimit());
         cold.SetValue(par, x);
         auto independent = MnMigrad(fcn, cold, MnStrategy(1))(maxcalls - nfcn, tolerance);
         nfcn += independent.NFcn();
         if (independent.HasReachedCallLimit() || nfcn > maxcalls)
            return MnCross(state, nfcn, MnCross::CrossFcnLimit());
         if (!independent.IsValid() || !std::isfinite(independent.Fval()))
            break;
         if (!valid || independent.Fval() < state.Fval())
            state = independent.UserState();
      }
      // A profile may approach the target from below without ever crossing it.
      // The inner point is below target, so require a validated outer point.
      if (residual() >= 0. && residual() < profileTolerance * up) {
         if (auto failure = ValidateProfile(fcn, strategy, reference, state, cold, tolerance, maxcalls, nfcn))
            return *failure;
         if (residual() >= 0.)
            return MnCross(a - 1., state, nfcn);
         // A better branch invalidates the old outer endpoint too.
         bracketed = false;
      }
      if (residual() > 0.) {
         hi = a;
         upperResidual = residual();
         bracketed = true;
      } else {
         if (state.Fval() - reference.Fval() < -profileTolerance * up)
            return MnCross(state, nfcn, MnCross::CrossNewMin());
         if (bounded && x == bound)
            return MnCross(state, nfcn, MnCross::CrossParLimit());
         inner = state;
         lo = a;
         // Reprofile a stale outer endpoint instead of converging on a jump.
         recheck = bracketed && hi - lo < profileTolerance;
      }
   }
   if (nfcn >= maxcalls)
      return MnCross(inner, nfcn, MnCross::CrossFcnLimit());
   print.Warn("Could not validate the profile crossing");
   return MnCross(inner, nfcn);
}

} // namespace

MnMinos::MnMinos(const FCNBase &fcn, const FunctionMinimum &min, unsigned int stra)
   : fFCN(fcn), fMinimum(min), fStrategy(MnStrategy(stra))
{
   MnPrint print("MnMinos");

   // construct from FCN + Minimum
   // check if Error definition  has been changed, in case re-update errors
   if (fcn.Up() != min.Up()) {
      print.Warn("MnMinos: UP value has changed, need to update FunctionMinimum class");
   }
}

MnMinos::MnMinos(const FCNBase &fcn, const FunctionMinimum &min, const MnStrategy &stra)
   : fFCN(fcn), fMinimum(min), fStrategy(stra)
{
   MnPrint print("MnMinos");

   // construct from FCN + Minimum
   // check if Error definition  has been changed, in case re-update errors
   if (fcn.Up() != min.Up()) {
      print.Warn("UP value has changed, need to update FunctionMinimum class");
   }
}

std::pair<double, double> MnMinos::operator()(unsigned int par, unsigned int maxcalls, double toler) const
{
   // do Minos analysis given the parameter index returning a pair for (lower,upper) errors
   MinosError mnerr = Minos(par, maxcalls, toler);
   return mnerr();
}

double MnMinos::Lower(unsigned int par, unsigned int maxcalls, double toler) const
{
   // get lower error for parameter par

   MnCross aopt = Loval(par, maxcalls, toler);

   MinosError mnerr(par, fMinimum.UserState().Value(par), aopt, MnCross());

   return mnerr.Lower();
}

double MnMinos::Upper(unsigned int par, unsigned int maxcalls, double toler) const
{
   // upper error for parameter par

   MnCross aopt = Upval(par, maxcalls, toler);

   MinosError mnerr(par, fMinimum.UserState().Value(par), MnCross(), aopt);

   return mnerr.Upper();
}

MinosError MnMinos::Minos(unsigned int par, unsigned int maxcalls, double toler) const
{
   // do full minos error analysis (lower + upper) for parameter par

   MnPrint print("MnMinos");

   MnCross up = Upval(par, maxcalls, toler);

   print.Debug("Function calls to find upper error", up.NFcn());

   MnCross lo = Loval(par, maxcalls, toler);

   print.Debug("Function calls to find lower error", lo.NFcn());

   print.Debug("return Minos error", lo.Value(), ",", up.Value());

   return MinosError(par, fMinimum.UserState().Value(par), lo, up);
}

/// Get crossing value in the parameter direction
/// \param direction 1 upper value, -1 lower value
/// \param par parameter index
/// \param maxcalls maximum number of function calls, if 0, it will be replaced by 
/// `2 * (nvar + 1) * (200 + 100 * nvar + 5 * nvar * nvar` where `nvar` is number of variable parameters
/// \param toler tolerance used for Migrad minimizations
MnCross MnMinos::FindCrossValue(int direction, unsigned int par, unsigned int maxcalls, double toler) const
{
   assert(direction == 1 || direction == -1);

   MnPrint print("MnMinos");

   print.Info("Determination of", direction == 1 ? "upper" : "lower", "Minos error for parameter", par);

   assert(fMinimum.IsValid());
   assert(!fMinimum.UserState().Parameter(par).IsFixed());
   assert(!fMinimum.UserState().Parameter(par).IsConst());

   if (maxcalls == 0) {
      unsigned int nvar = fMinimum.UserState().VariableParameters();
      maxcalls = 2 * (nvar + 1) * (200 + 100 * nvar + 5 * nvar * nvar);
   }

   std::vector<unsigned int> para(1, par);

   MnUserParameterState upar = fMinimum.UserState();
   // An outward scan from the exact limit has no feasible step. The
   // truncated direction would be zero, losing which limit we reached.
   const auto &parameter = upar.Parameter(par);
   if ((direction > 0 && parameter.HasUpperLimit() && parameter.Value() == parameter.UpperLimit()) ||
       (direction < 0 && parameter.HasLowerLimit() && parameter.Value() == parameter.LowerLimit())) {
      upar.Fix(par);
      return MnCross(upar, 0, MnCross::CrossParLimit());
   }

   double err = direction * upar.Error(par);
   double val = upar.Value(par) + err;
   // check if we do not cross limits
   if (direction == 1 && upar.Parameter(par).HasUpperLimit()) {
      val = std::min(val, upar.Parameter(par).UpperLimit());
   }
   if (direction == -1 && upar.Parameter(par).HasLowerLimit()) {
      val = std::max(val, upar.Parameter(par).LowerLimit());
   }
   // recompute err in case it was truncated for the limit
   err = val - upar.Value(par);
   if (fValidateProfile && upar.VariableParameters() > 1)
      return ValidatedCrossing(fFCN, fStrategy.NextLower(), upar, fMinimum.Seed().Trafo(), par, err, 0.5 * toler,
                               maxcalls);
   std::vector<double> xmid(1, val);
   std::vector<double> xdir(1, err);

   double up = fFCN.Up();
   unsigned int ind = upar.IntOfExt(par);
   // get error matrix (methods return a copy)
   MnAlgebraicSymMatrix m = fMinimum.Error().Matrix();
   // get internal parameters
   const MnAlgebraicVector &xt = fMinimum.Parameters().Vec();
   // LM:  change to use err**2 (m(i,i) instead of err as in F77 version
   double xunit = std::sqrt(up / m(ind, ind));
   // LM (29/04/08) bug: change should be done in internal variables
   // set the initial value for the other parameters that we are going to fit in MnCross
   for (unsigned int i = 0; i < m.Nrow(); i++) {
      if (i == ind)
         continue;
      double xdev = xunit * m(ind, i);
      double xnew = xt(i) + direction * xdev;

      // transform to external values
      unsigned int ext = upar.ExtOfInt(i);

      double unew = upar.Int2ext(i, xnew);

      // take into account limits
      if (upar.Parameter(ext).HasUpperLimit()) {
         unew = std::min(unew, upar.Parameter(ext).UpperLimit());
      }
      if (upar.Parameter(ext).HasLowerLimit()) {
         unew = std::max(unew, upar.Parameter(ext).LowerLimit());
      }

      print.Debug("Parameter", ext, "is set from", upar.Value(ext), "to", unew);

      upar.SetValue(ext, unew);
   }

   upar.Fix(par);
   upar.SetValue(par, val);

   print.Debug("Parameter", par, "is fixed and set from", fMinimum.UserState().Value(par), "to", val, "delta =", err);

   MnFunctionCross cross(fFCN, upar, fMinimum.Fval(), fStrategy);
   MnCross aopt = cross(para, xmid, xdir, toler, maxcalls);

   print.Debug("aopt value found from MnFunctionCross =", aopt.Value());

   const char *par_name = upar.Name(par);
   if (aopt.AtMaxFcn())
      print.Warn("maximum number of function calls exceeded for Parameter", par_name);
   if (aopt.NewMinimum())
      print.Warn("new Minimum found while looking for Parameter", par_name);
   if (direction == 1) {
      if (aopt.AtLimit())
         print.Warn("parameter", par_name, "is at Upper limit");
      if (!aopt.IsValid())
         print.Warn("could not find Upper Value for Parameter", par_name);
   } else {
      if (aopt.AtLimit())
         print.Warn("parameter", par_name, "is at Lower limit");
      if (!aopt.IsValid())
         print.Warn("could not find Lower Value for Parameter", par_name);
   }

   print.Info("end of Minos scan for", direction == 1 ? "up" : "low", "interval for parameter", upar.Name(par));

   return aopt;
}

MnCross MnMinos::Upval(unsigned int par, unsigned int maxcalls, double toler) const
{
   // return crossing in the lower parameter direction
   return FindCrossValue(1, par, maxcalls, toler);
}

MnCross MnMinos::Loval(unsigned int par, unsigned int maxcalls, double toler) const
{
   // return crossing in the lower parameter direction
   return FindCrossValue(-1, par, maxcalls, toler);
}

} // namespace Minuit2

} // namespace ROOT
