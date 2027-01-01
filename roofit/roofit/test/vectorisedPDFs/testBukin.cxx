// Author: Stephan Hageboeck, CERN  26 Apr 2019

/*****************************************************************************
 * RooFit
 * Authors:                                                                  *
 *   WV, Wouter Verkerke, UC Santa Barbara, verkerke@slac.stanford.edu       *
 *   DK, David Kirkby,    UC Irvine,         dkirkby@uci.edu                 *
 *                                                                           *
 * Copyright (c) 2000-2019, Regents of the University of California          *
 *                          and Stanford University. All rights reserved.    *
 *                                                                           *
 * Redistribution and use in source and binary forms,                        *
 * with or without modification, are permitted according to the terms        *
 * listed in LICENSE (http://roofit.sourceforge.net/license.txt)             *
 *****************************************************************************/

#include "VectorisedPDFTests.h"
#include "RooBukinPdf.h"

#include "RooFit/Evaluator.h"
#include "RooFormulaVar.h"

#include <algorithm>
#include <cmath>
#include <vector>

class TestBukin : public PDFTest {
protected:
   TestBukin() : PDFTest("Bukin")
   {
      auto x = std::make_unique<RooRealVar>("x", "x", 0.6, -15., 10.);
      auto Xp = std::make_unique<RooRealVar>("Xp", "Xp", 0.5, -3., 5.);
      auto sigp = std::make_unique<RooRealVar>("sigp", "sigp", 3., 1., 5.);
      auto xi = new RooRealVar("xi", "xi", -0.2, -0.3, 0.3);
      auto rho1 = new RooRealVar("rho1", "rho1", -0.1, -0.3, -0.05);
      auto rho2 = new RooRealVar("rho2", "rho2", 0.15, 0.05, 0.25);
      _pdf = std::make_unique<RooBukinPdf>("bukin", "bukin", *x, *Xp, *sigp, *xi, *rho1, *rho2);
      xi->setConstant(true);
      rho1->setConstant(true);
      rho2->setConstant(true);

      _variables.addOwned(std::move(x));

      // for (auto var : {x}) {
      //_variablesToPlot.add(*var);
      //}

      _parameters.addOwned(std::move(Xp));
      _parameters.addOwned(std::move(sigp));

      _toleranceParameter = 3e-5;
      _toleranceCompareBatches = 2.5e-14;
      //_toleranceCompareLogs{2.E-14};
   }
};

COMPARE_FIXED_VALUES_UNNORM(TestBukin, CompareFixedValuesUnnorm)
COMPARE_FIXED_VALUES_NORM(TestBukin, CompareFixedValuesNorm)
COMPARE_FIXED_VALUES_NORM_LOG(TestBukin, CompareFixedNormLog)
FIT_TEST_BATCH(TestBukin, RunBatch)

TEST(RooBukinPdf, SmallAsymmetry)
{
   RooRealVar x{"x", "x", -5., 5.};
   RooRealVar xi{"xi", "xi", -0.5, 0.5};
   RooRealVar peak{"peak", "peak", 0.};
   RooRealVar width{"width", "width", 1., 0.5, 2.};
   RooRealVar rhoL{"rhoL", "rhoL", -0.1, -0.5, -0.01};
   RooRealVar rhoR{"rhoR", "rhoR", 0.1, 0.01, 0.5};
   RooBukinPdf pdf{"pdf", "pdf", x, peak, width, xi, rhoL, rhoR};
   const double halfWidth = std::sqrt(2 * std::log(2.));
   const double oldThreshold = std::exp(-6.);
   const double eps = 1.e-10;

   for (double a : {0., 1.e-12, 0.002, oldThreshold - eps, oldThreshold, oldThreshold + eps, 0.2}) {
      for (double sign : {-1., 1.}) {
         xi.setVal(sign * a);
         const double r = std::hypot(1., a);
         const double shift = sign * a / r;
         const double left = halfWidth * (shift - 1.);
         const double right = halfWidth * (shift + 1.);
         // Halfway in the logarithmic core coordinate, the exponent is -log(2)/4.
         const double mid = halfWidth * (1. + sign * a / (r + 1.)) / (2 * r);
         const std::vector<double> points{left - eps, left + eps, 0., mid, right - eps, right + eps};
         const std::vector<double> expected{0.5, 0.5, 1., std::exp2(-0.25), 0.5, 0.5};
         RooFit::Evaluator evaluator{pdf};
         evaluator.setInput("x", points, false);
         const auto batch = evaluator.run();
         ASSERT_EQ(batch.size(), points.size());
         for (std::size_t i = 0; i < points.size(); ++i) {
            x.setVal(points[i]);
            EXPECT_NEAR(pdf.getVal(), expected[i], 2.e-10) << "xi=" << xi.getVal() << ", x=" << points[i];
            EXPECT_NEAR(batch[i], expected[i], 2.e-10) << "xi=" << xi.getVal() << ", x=" << points[i];
         }
      }
   }
}

TEST(RooBukinPdf, AnalyticalIntegral)
{
   RooRealVar x{"x", "", 1., 20.};
   RooRealVar peak{"peak", "", 5.};
   RooRealVar width{"width", "", 1.};
   RooRealVar xi{"xi", "", 0.};
   RooRealVar rhoL{"rhoL", "", -0.1};
   RooRealVar rhoR{"rhoR", "", 0.};
   RooBukinPdf pdf{"pdf", "", x, peak, width, xi, rhoL, rhoR};
   RooArgSet obs{x}, analytical;
   ASSERT_EQ(pdf.getAnalyticalIntegral(obs, analytical), 1);
   ASSERT_TRUE(analytical.contains(x));
   std::unique_ptr<RooAbsReal> full{pdf.createIntegral(obs)};

   // Integrate the original scalar shape by Simpson's rule, splitting at both joins.
   auto reference = [&](double lo, double hi) {
      auto value = [&](double y) {
         x.setVal(y);
         return pdf.getVal();
      };
      const double h = width.getVal() * std::sqrt(2. * std::log(2.));
      const double shift = xi.getVal() / std::hypot(1., xi.getVal());
      double sum = 0.;
      for (double edge : {peak.getVal() + h * (shift - 1.), peak.getVal() + h * (shift + 1.), hi}) {
         const double end = std::min(edge, hi);
         if (end <= lo)
            continue;
         constexpr int n = 4096;
         const double step = (end - lo) / n;
         double part = value(lo) + value(end);
         for (int i = 1; i < n; ++i)
            part += (i % 2 ? 4. : 2.) * value(lo + i * step);
         sum += part * step / 3.;
         lo = end;
      }
      return sum;
   };

   for (double skew : {0., -1.e-12, 0.002, -0.2, 0.25}) {
      xi.setVal(skew);
      for (double tail : {0., -0.25, 0.001, 1.e-10}) {
         rhoR.setVal(tail);
         // Nearby peaks that produced a discontinuous numerical normalization.
         for (double m : {5.351091845659452, 5.347250711924288}) {
            peak.setVal(m);
            EXPECT_NEAR(full->getVal(), reference(1., 20.), 2.e-10);
         }
         for (double start : {1., 4., 5., 8.}) {
            x.setRange("part", start, start + 1.);
            std::unique_ptr<RooAbsReal> part{pdf.createIntegral(obs, RooFit::Range("part"))};
            const double expected = reference(start, start + 1.);
            EXPECT_NEAR(part->getVal(), expected, 1.e-10 * expected);
         }
      }
   }
   RooFormulaVar movingPeak{"movingPeak", "0.5*@0", RooArgList{x}};
   RooBukinPdf dependent{"dependent", "", x, movingPeak, width, xi, rhoL, rhoR};
   analytical.removeAll();
   EXPECT_EQ(dependent.getAnalyticalIntegral(obs, analytical), 0);
}

TEST(RooBukinPdf, TailCutoff)
{
   RooRealVar x{"x", "", -1000., 1000.};
   RooRealVar peak{"peak", "", 0.};
   RooRealVar width{"width", "", 1.};
   RooRealVar xi{"xi", "", 0.};
   RooRealVar rhoL{"rhoL", "", -0.1};
   RooRealVar rhoR{"rhoR", "", 0.002};
   RooBukinPdf pdf{"pdf", "", x, peak, width, xi, rhoL, rhoR};
   const double h = std::sqrt(2. * std::log(2.));
   x.setRange("gap", 121. * h, 501. * h);
   x.setRange("rising", 701. * h, 801. * h);
   x.setRange("above", 801. * h, 820. * h);
   EXPECT_EQ(pdf.analyticalIntegral(1, "gap"), 0.);
   EXPECT_EQ(pdf.analyticalIntegral(1, "above"), 0.);
   // Independent quadrature of h*exp(0.002*t^2 - (1+2*t)*log(2))
   // from t=700 up to the positive root of exponent=100.
   EXPECT_NEAR(pdf.analyticalIntegral(1, "rising") / 1.91930592311109e43, 1., 1.e-10);
}
