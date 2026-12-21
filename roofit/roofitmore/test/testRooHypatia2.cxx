// Author: Jonas Rembser, CERN  01/2025

#include <RooNumIntConfig.h>
#include <RooAbsPdf.h>
#include <RooConstVar.h>
#include <RooHypatia2.h>
#include <RooRealVar.h>
#include <RooWorkspace.h>

#include "gtest/gtest.h"

#include <cmath>

TEST(RooHypatia2, AnalyticIntegration)
{
   RooWorkspace ws;

   // For analytical integration over x, zeta and beta need to be constant.
   ws.factory("Hypatia2::hypatia("
              "x[0.0, -10., 10.], "
              "lambda[-1.0, -100., -0.01], "
              "0.0," // zeta: constant
              "0.0," // beta: constant
              "sigma[1.0, 0.01, 10.], "
              "mu[0.0], "
              "a[50., 0.01, 1000.], "
              "n[1.5, 0.01, 10.], "
              "a2[1.0, 0.01, 1000.], "
              "n2[0.1, 0.01, 10.])");

   RooRealVar &x = *ws.var("x");

   RooAbsPdf *hypatia = ws.pdf("hypatia");

   // Numeric integrator config with sufficient precision for the reference
   // values
   RooNumIntConfig intConfig(*RooAbsReal::defaultIntegratorConfig());
   intConfig.setEpsAbs(1.E-15);
   intConfig.setEpsRel(1.E-12);

   intConfig.getConfigSection("RooIntegrator1D").setRealValue("maxSteps", 100);

   std::unique_ptr<RooAbsPdf> hypatiaNumInt{static_cast<RooAbsPdf *>(hypatia->clone())};
   hypatiaNumInt->setIntegratorConfig(intConfig);
   hypatiaNumInt->forceNumInt(true);

   // Integral objects
   std::unique_ptr<RooAbsReal> integral{hypatia->createIntegral(x)};
   std::unique_ptr<RooAbsReal> numInt{hypatiaNumInt->createIntegral(x)};

   const double integralVal = integral->getVal();
   const double integralRefVal = numInt->getVal();

   // TODO: extend test to cover all code branches of
   // RooHypatia2::analyticalIntegral().
   EXPECT_NEAR(integralVal, integralRefVal, 0.01 * integralRefVal);
}

TEST(RooHypatia2, UnitTailExponent)
{
   RooRealVar x{"x", "x", -2., 2.};
   RooRealVar lambda{"lambda", "lambda", -1.5, -3., -1.};
   RooRealVar nL{"nL", "nL", 1., 0., 3.};
   RooRealVar nR{"nR", "nR", 1., 0., 3.};
   RooConstVar zero{"zero", "zero", 0.};
   RooConstVar one{"one", "one", 1.};
   RooHypatia2 pdf{"pdf", "pdf", x, lambda, zero, zero, one, zero, one, nL, one, nR};

   // At n = 1 the core is (1+x^2)^-2 and the tails are 1/(4*(2*|x|-1)).
   const double halfCore = 0.25 + std::atan(1.) / 2;
   const double tail = std::log(3.) / 8;
   auto check = [&](double lo, double hi, double expected) {
      x.setRange("window", lo, hi);
      std::unique_ptr<RooAbsReal> integral{pdf.createIntegral(x, "window")};
      EXPECT_NEAR(integral->getVal(), expected, 1.e-12) << "range [" << lo << ", " << hi << "]";
   };

   // The change in the true integral over these perturbations is below the tolerance.
   for (double n : {1., 1. - 1.e-14, 1. + 1.e-14}) {
      SCOPED_TRACE(n - 1.);
      nL.setVal(n);
      nR.setVal(2.);
      check(-2., -1.25, std::log(2.) / 8);
      check(-2., 0., tail + halfCore);
      // The opposite tail with n = 2 contributes the integral of 1/(4*x^2).
      check(-2., 2., tail + 2 * halfCore + 0.125);
      nL.setVal(2.);
      nR.setVal(n);
      check(1.25, 2., std::log(2.) / 8);
      check(0., 2., halfCore + tail);
      nL.setVal(n);
      check(-2., 2., 2 * (halfCore + tail));
   }

   nL.setVal(0.);
   check(-2., -1., 0.25);
}
