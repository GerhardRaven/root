// Author: Jonas Rembser, CERN  01/2025

#include <RooNumIntConfig.h>
#include <RooAbsPdf.h>
#include <RooConstVar.h>
#include <RooFit/Evaluator.h>
#include <RooHypatia2.h>
#include <RooRealVar.h>
#include <RooWorkspace.h>

#include "gtest/gtest.h"

#include <cmath>
#include <memory>
#include <vector>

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

TEST(RooHypatia2, TinyTailExponent)
{
   RooRealVar x{"x", "x", -2., 2.};
   RooRealVar lambda{"lambda", "lambda", -1.5, -3., -1.};
   RooRealVar n{"n", "n", 1.e-16, 0., 1.};
   RooConstVar zero{"zero", "zero", 0.};
   RooConstVar one{"one", "one", 1.};
   RooHypatia2 pdf{"pdf", "pdf", x, lambda, zero, zero, one, zero, one, n, one, n};

   // The scale n/2 disappears when added to -1. Both tails are constant to within the tolerance.
   std::unique_ptr<RooAbsReal> integral{pdf.createIntegral(x)};
   EXPECT_NEAR(integral->getVal(), 1. + std::atan(1.), 1.e-12);
   const std::vector<double> points{-2., 2.};
   for (double point : points) {
      x.setVal(point);
      EXPECT_NEAR(pdf.getVal(), 0.25, 1.e-12);
   }

   RooFit::Evaluator evaluator{pdf};
   evaluator.setInput("x", points, false);
   auto checkBatch = [&] {
      const auto values = evaluator.run();
      ASSERT_EQ(values.size(), points.size());
      for (double value : values)
         EXPECT_NEAR(value, 0.25, 1.e-12);
   };
   checkBatch();
   // Also exercise the generic evaluator where n varies per event.
   const std::vector<double> exponents{1.e-16, 1.e-20};
   evaluator.setInput("n", exponents, false);
   checkBatch();
}

TEST(RooHypatia2, AsymmetricTails)
{
   RooRealVar x{"x", "x", -2., 2.};
   RooRealVar lambda{"lambda", "lambda", -1.5, -3., -1.};
   RooConstVar zero{"zero", "zero", 0.};
   RooConstVar one{"one", "one", 1.};
   RooConstVar half{"half", "half", 0.5};
   RooHypatia2 pdf{"pdf", "pdf", x, lambda, zero, zero, one, zero, one, zero, half, one};

   // The left tail is constant at 1/4. The right tail starts at 1/2 and equals (2/5)/(x + 1/8).
   x.setRange("right", 1., 2.);
   std::unique_ptr<RooAbsReal> right{pdf.createIntegral(x, "right")};
   EXPECT_NEAR(right->getVal(), 0.4 * std::log(17. / 9.), 1.e-12);
   const double core = 0.25 + 0.2 + 0.5 * (std::atan(1.) + std::atan(0.5));
   std::unique_ptr<RooAbsReal> full{pdf.createIntegral(x)};
   EXPECT_NEAR(full->getVal(), 0.25 + core + 0.4 * std::log(17. / 5.), 1.e-12);
}

TEST(RooHypatia2, TailReflection)
{
   RooRealVar x{"x", "x", -2., 2.};
   RooRealVar lambda{"lambda", "lambda", -1.5, -3., -1.};
   RooRealVar beta{"beta", "beta", 0.125, -1., 1.};
   RooConstVar zero{"zero", "zero", 0.};
   RooConstVar one{"one", "one", 1.};
   RooHypatia2 pdf{"pdf", "pdf", x, lambda, zero, beta, one, zero, one, one, one, one};

   // With symmetric tail parameters, f(-x, beta) = f(x, -beta).
   // At x = 1 the height is exp(beta)/4 and the logarithmic derivative is beta - 2.
   auto rightTailAtTwo = [](double b) { return std::exp(b) / (4. * (3. - b)); };
   const double b = beta.getVal();
   const std::vector<double> points{-2., 2.};
   x.setVal(-2.);
   EXPECT_NEAR(pdf.getVal(), rightTailAtTwo(-b), 1.e-14);
   x.setVal(2.);
   EXPECT_NEAR(pdf.getVal(), rightTailAtTwo(b), 1.e-14);

   RooFit::Evaluator evaluator{pdf};
   evaluator.setInput("x", points, false);
   const auto fixed = evaluator.run();
   ASSERT_EQ(fixed.size(), points.size());
   EXPECT_NEAR(fixed[0], rightTailAtTwo(-b), 1.e-14);
   EXPECT_NEAR(fixed[1], rightTailAtTwo(b), 1.e-14);

   // Vary beta per event to exercise the generic batch evaluator.
   const std::vector<double> betas{b, -b};
   evaluator.setInput("beta", betas, false);
   const auto reflected = evaluator.run();
   ASSERT_EQ(reflected.size(), points.size());
   EXPECT_NEAR(reflected[0], rightTailAtTwo(-b), 1.e-14);
   EXPECT_NEAR(reflected[1], rightTailAtTwo(-b), 1.e-14);
}
