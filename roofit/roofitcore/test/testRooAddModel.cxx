#include <RooAddModel.h>
#include <RooConstVar.h>
#include <RooDataSet.h>
#include <RooDecay.h>
#include <RooFormulaVar.h>
#include <RooGaussModel.h>
#include <RooRealVar.h>

#include <gtest/gtest.h>

#include <cmath>
#include <memory>
#include <utility>

TEST(RooAddModel, NestedConvolution)
{
   using namespace RooFit;
   RooRealVar x{"x", "", -2., 5.};
   RooRealVar tau{"tau", "", 0.1};
   RooRealVar f{"f", "", 0.3, 0., 1.};
   RooRealVar g{"g", "", 0.2, 0., 1.};
   RooGaussModel a{"a", "", x, RooConst(0.), RooConst(0.08)};
   RooGaussModel b{"b", "", x, RooConst(0.), RooConst(0.04)};
   RooGaussModel c{"c", "", x, RooConst(0.), RooConst(1.)};

   RooAddModel core{"core", "", {a, b}, {f}};
   RooAddModel nested{"nested", "", {c, core}, {g}};
   RooFormulaVar weight{"weight", "(1-@0)*@1", {g, f}};
   RooAddModel flat{"flat", "", {c, a, b}, {g, weight}};
   RooDecay decay{"decay", "", x, tau, nested, RooDecay::SingleSided};
   RooDecay reference{"reference", "", x, tau, flat, RooDecay::SingleSided};

   RooArgSet obs{x};
   RooDataSet data{"data", "", obs};
   const double points[] = {-0.45, -0.08, -0.05, -0.02, 0., 0.07, 0.1, 0.2, 0.4, 1.5};
   for (double t : points) {
      x.setVal(t);
      data.add(obs);
   }

   // The convolution has a non-unit integral. Normalizing just the inner
   // mixture would change the relative weight of the broad Gaussian.
   std::unique_ptr<RooAbsReal> nll{decay.createNLL(data, EvalBackend("cpu"))};
   std::unique_ptr<RooAbsReal> flatNll{reference.createNLL(data, EvalBackend("cpu"))};
   x.setRange("window", -0.5, 1.6);
   std::unique_ptr<RooAbsReal> integral{decay.createIntegral(obs, NormSet(obs), Range("window"))};
   std::unique_ptr<RooAbsReal> flatIntegral{reference.createIntegral(obs, NormSet(obs), Range("window"))};

   for (auto [inner, outer] : {std::pair{0.3, 0.2}, std::pair{0.7, 0.2}, std::pair{0.7, 0.5}}) {
      f.setVal(inner);
      g.setVal(outer);
      double expected = 0.;
      for (double t : points) {
         x.setVal(t);
         const double value = reference.getVal(obs);
         EXPECT_NEAR(decay.getVal(obs), value, 1.e-12);
         expected -= std::log(value);
      }
      EXPECT_NEAR(flatNll->getVal(), expected, 1.e-10);
      EXPECT_NEAR(nll->getVal(), expected, 1.e-10);
      EXPECT_NEAR(integral->getVal(), flatIntegral->getVal(), 1.e-12);
   }
}
