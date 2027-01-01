/*****************************************************************************
 * Project: RooFit                                                           *
 * Package: RooFitModels                                                     *
 * @(#)root/roofit:$Id$
 * Authors:                                                                  *
 *   RW, Ruddick William  UC Colorado        wor@slac.stanford.edu           *
 *                                                                           *
 * Copyright (c) 2000-2005, Regents of the University of California          *
 *                          and Stanford University. All rights reserved.    *
 *                                                                           *
 * Redistribution and use in source and binary forms,                        *
 * with or without modification, are permitted according to the terms        *
 * listed in LICENSE (http://roofit.sourceforge.net/license.txt)             *
 *****************************************************************************/

/** \class RooBukinPdf
    \ingroup Roofit

The RooBukinPdf implements the NovosibirskA function. For the parameters, see
RooBukinPdf().

Credits:
May 26, 2003.
A.Bukin, Budker INP, Novosibirsk

\image html RooBukin.png
http://www.slac.stanford.edu/BFROOT/www/Organization/CollabMtgs/2003/detJuly2003/Tues3a/bukin.ps
**/

#include "RooBukinPdf.h"
#include "RooRealVar.h"
#include "RooHelpers.h"
#include "RooBatchCompute.h"
#include "RooHeterogeneousMath.h"
#include "RooMath.h"

#include <algorithm>
#include <cassert>
#include <cmath>


////////////////////////////////////////////////////////////////////////////////
/// Construct a Bukin PDF.
/// \param name  The name of the PDF for RooFit's bookkeeping.
/// \param title The title for e.g. plotting it.
/// \param _x    The variable.
/// \param _Xp   The peak position.
/// \param _sigp The peak width as FWHM divided by 2*sqrt(2*log(2))=2.35
/// \param _xi   Peak asymmetry. Use values around 0.
/// \param _rho1 Left tail. Use slightly negative starting values.
/// \param _rho2 Right tail. Use slightly positive starting values.
RooBukinPdf::RooBukinPdf(const char *name, const char *title,
          RooAbsReal& _x,    RooAbsReal& _Xp,
          RooAbsReal& _sigp, RooAbsReal& _xi,
          RooAbsReal& _rho1, RooAbsReal& _rho2) :
  // The two addresses refer to our first dependent variable and
  // parameter, respectively, as declared in the rdl file
  RooAbsPdf(name, title),
  x("x","x",this,_x),
  Xp("Xp","Xp",this,_Xp),
  sigp("sigp","sigp",this,_sigp),
  xi("xi","xi",this,_xi),
  rho1("rho1","rho1",this,_rho1),
  rho2("rho2","rho2",this,_rho2)
{
    RooHelpers::checkRangeOfParameters(this, {&_sigp}, 0.0);
    RooHelpers::checkRangeOfParameters(this, {&_rho1},-1.0, 0.0);
    RooHelpers::checkRangeOfParameters(this, {&_rho2}, 0.0, 1.0);
    RooHelpers::checkRangeOfParameters(this, {&_xi}, -1.0, 1.0);
}

////////////////////////////////////////////////////////////////////////////////
/// Copy a Bukin PDF.
RooBukinPdf::RooBukinPdf(const RooBukinPdf& other, const char *name):
  RooAbsPdf(other,name),
  x("x",this,other.x),
  Xp("Xp",this,other.Xp),
  sigp("sigp",this,other.sigp),
  xi("xi",this,other.xi),
  rho1("rho1",this,other.rho1),
  rho2("rho2",this,other.rho2)

{
}

////////////////////////////////////////////////////////////////////////////////
/// Implementation

double RooBukinPdf::evaluate() const
{
   const double exponent = RooHeterogeneousMath::bukinExponent(x, Xp, sigp, xi, rho1, rho2);
   return std::abs(exponent) > 100. ? 0. : std::exp(exponent);
}

namespace {

// In units of the distance from the peak to the join, integrate
// exp(rho*t^2 - b*t - log(2)) outwards from the join (t >= 0).
double tailIntegral(double lo, double hi, double rho, double b)
{
   const double ln2 = std::log(2.);
   const double limit = 100. - ln2;
   if (rho == 0.) {
      hi = std::min(hi, limit / b);
      return hi > lo ? -0.5 * std::exp(-b * lo) * std::expm1(-b * (hi - lo)) / b : 0.;
   }

   // Completing the square can introduce overflowing prefactors as rho -> 0.
   // Use erfcx for a concave exponent and Dawson's integral for a convex one.
   const double scale = std::sqrt(std::abs(rho));
   auto primitive = [=](double t) {
      const double u = (rho * t - 0.5 * b) / scale;
      const double scaled = rho < 0. ? -RooMath::faddeeva({0., -u}).real() : RooMath::faddeeva({u, 0.}).imag();
      return std::exp((rho * t - b) * t - ln2) * (0.5 * std::sqrt(M_PI) / scale) * scaled;
   };
   auto integrate = [&](double a, double c) {
      if (c <= a)
         return 0.;
      // Avoid subtracting nearly equal primitives for very short intervals.
      const double mid = a + 0.5 * (c - a);
      if ((c - a) * (std::abs(2. * rho * mid - b) + scale) < 1.e-7)
         return (c - a) * std::exp((rho * mid - b) * mid - ln2);
      return primitive(c) - primitive(a);
   };

   // Match evaluate()'s |exponent| <= 100 cut. A rising tail can cross
   // -100 twice before reaching +100. Use the conjugate for the smaller root.
   const double discriminant = b * b - 4. * rho * limit;
   if (rho > 0.)
      hi = std::min(hi, (b + std::sqrt(b * b + 4. * rho * (100. + ln2))) / (2. * rho));
   if (discriminant <= 0.)
      return integrate(lo, hi);
   const double q = 0.5 * (b + std::sqrt(discriminant));
   const double first = integrate(lo, std::min(hi, limit / q));
   return rho < 0. ? first : first + integrate(std::max(lo, q / rho), hi);
}

} // namespace

Int_t RooBukinPdf::getAnalyticalIntegral(RooArgSet &allVars, RooArgSet &analVars, const char *) const
{
   for (auto param : {&Xp, &sigp, &xi, &rho1, &rho2}) {
      if (param->arg().dependsOn(x.arg()))
         return 0;
   }
   return matchArgs(allVars, analVars, x) ? 1 : 0;
}

////////////////////////////////////////////////////////////////////////////////
/// Integrate in the dimensionless coordinate used by bukinExponent().
double RooBukinPdf::analyticalIntegral([[maybe_unused]] Int_t code, const char *rangeName) const
{
   assert(code == 1);
   const double ln2 = std::log(2.);
   const double halfWidth = sigp * std::sqrt(2. * ln2);
   const double lo = (x.min(rangeName) - Xp) / halfWidth;
   const double hi = (x.max(rangeName) - Xp) / halfWidth;
   const double skew = xi;
   const double r = std::sqrt(1. + skew * skew);
   const double left = skew / r - 1.;
   const double right = skew / r + 1.;
   const double a = std::asinh(skew);
   const double ratio = skew == 0. ? 1. : skew / a;
   double area = 0.;
   if (lo < left)
      area -= left * tailIntegral(std::max(0., (hi - left) / left), (lo - left) / left, rho1,
                                  2. * ln2 * ratio / (r - skew));
   if (hi > right)
      area += right * tailIntegral(std::max(0., (lo - right) / right), (hi - right) / right, rho2,
                                   2. * ln2 * ratio / (r + skew));

   // In the logarithmic core coordinate the Jacobian adds a linear term
   // to the Gaussian exponent. Complete the square, including the xi=0 limit.
   const double start = std::max(lo, left);
   const double end = std::min(hi, right);
   if (end > start) {
      const double shift = a / std::sqrt(ln2);
      auto t = [=](double z) {
         return skew == 0. ? z * std::sqrt(ln2) : std::log1p(2. * skew * r * z) / (2. * shift) - shift;
      };
      if (end - start < 1.e-8) {
         const double q = t(0.5 * (start + end)) + shift;
         area += (end - start) * std::exp(-q * q);
      } else {
         area += 0.5 * std::sqrt(M_PI / ln2) * std::exp(shift * shift) * (std::erf(t(end)) - std::erf(t(start))) /
                 (ratio * r);
      }
   }
   return halfWidth * area;
}

////////////////////////////////////////////////////////////////////////////////
/// Compute multiple values of Bukin distribution.
void RooBukinPdf::doEval(RooFit::EvalContext & ctx) const
{
  RooBatchCompute::compute(ctx.config(this), RooBatchCompute::Bukin, ctx.output(),
          {ctx.at(x), ctx.at(Xp), ctx.at(sigp), ctx.at(xi), ctx.at(rho1), ctx.at(rho2)});
}
