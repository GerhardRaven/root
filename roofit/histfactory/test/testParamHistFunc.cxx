// Tests for the ParamHistFunc
// Authors: Jonas Rembser, CERN  08/2022

#include <RooArgSet.h>
#include <RooBinning.h>
#include <RooConstVar.h>
#include <RooDataSet.h>
#include <RooGlobalFunc.h>
#include <RooRandom.h>
#include <RooRealVar.h>
#include <RooStats/HistFactory/ParamHistFunc.h>
#include <RooFit/Detail/NormalizationHelpers.h>
#include <RooFit/Evaluator.h>

#include "../src/RooFit/BatchModeDataHelpers.h"

#include <gtest/gtest.h>
#include <array>
#include <memory>

TEST(ParamHistFunc, NamedRange)
{
   double edges[] = {0., 1., 3., 6.};
   RooRealVar x{"x", "x", 0., 6.};
   x.setBinning(RooBinning(3, edges));
   x.setRange("window", 0.5, 4.);
   RooRealVar middle{"middle", "middle", 0.15, 0., 1.};
   ParamHistFunc f{"f", "f", {x}, RooArgList(0.2, middle, 1. / 6.)};

   std::unique_ptr<RooAbsReal> full{f.createIntegral(x)};
   std::unique_ptr<RooAbsReal> window{f.createIntegral(x, RooFit::Range("window"))};
   EXPECT_DOUBLE_EQ(full->getVal(), 1.);
   EXPECT_DOUBLE_EQ(window->getVal(), 17. / 30.);
   middle.setVal(0.25);
   EXPECT_DOUBLE_EQ(window->getVal(), 23. / 30.);
}

TEST(ParamHistFunc, UnequalBinVolumes)
{
   double xEdges[] = {0., 1., 3.};
   double yEdges[] = {0., 3., 7.};
   RooRealVar x{"x", "x", 0., 3.};
   RooRealVar y{"y", "y", 0., 7.};
   x.setBinning(RooBinning(2, xEdges));
   y.setBinning(RooBinning(2, yEdges));
   ParamHistFunc f{"f", "f", {x, y}, RooArgList(1., 2., 4., 8.)};

   std::unique_ptr<RooAbsReal> projection{f.createIntegral(x)};
   y.setVal(1.);
   EXPECT_DOUBLE_EQ(projection->getVal(), 5.);
   y.setVal(5.);
   EXPECT_DOUBLE_EQ(projection->getVal(), 20.);
   std::unique_ptr<RooAbsReal> full{f.createIntegral({x, y})};
   EXPECT_DOUBLE_EQ(full->getVal(), 3. * 5. + 4. * 20.);
}

TEST(ParamHistFunc, PartialIntegrals)
{
   // Separable bin heights let us compute each projection as a product of 1D integrals.
   RooRealVar x{"x", "x", 0., 2.};
   RooRealVar y{"y", "y", 0., 4.};
   RooRealVar z{"z", "z", 0., 3.};
   x.setBins(2);
   y.setBins(2);
   z.setBins(3);
   x.setRange("window", 0.5, 2.);
   y.setRange("window", 0., 2.);
   z.setRange("window", 1.5, 2.5);
   RooArgList params;
   for (double hz : {1., 3., 5.})
      for (double hy : {1., 7.})
         for (double hx : {1., 2.})
            params.add(RooFit::RooConst(hx * hy * hz));
   RooArgList axes{x, y, z};
   ParamHistFunc f{"f", "f", axes, params};

   for (int mask = 1; mask < 8; ++mask) {
      RooArgSet integrate;
      for (int i = 0; i < 3; ++i)
         if (mask & (1 << i))
            integrate.add(axes[i]);
      RooArgSet analytical;
      ASSERT_NE(f.getAnalyticalIntegralWN(integrate, analytical, nullptr, "window"), 0);
      EXPECT_TRUE(analytical.equals(integrate));
      std::unique_ptr<RooAbsReal> full{f.createIntegral(integrate)};
      std::unique_ptr<RooAbsReal> window{f.createIntegral(integrate, RooFit::Range("window"))};
      for (bool last : {false, true}) {
         x.setVal(last ? 1.5 : 0.5);
         y.setVal(last ? 3. : 1.);
         z.setVal(last ? 2.75 : 0.25);
         const double hx = last ? 2. : 1.;
         const double hy = last ? 7. : 1.;
         const double hz = last ? 5. : 1.;
         EXPECT_DOUBLE_EQ(full->getVal(), (mask & 1 ? 3. : hx) * (mask & 2 ? 16. : hy) * (mask & 4 ? 9. : hz));
         EXPECT_DOUBLE_EQ(window->getVal(), (mask & 1 ? 2.5 : hx) * (mask & 2 ? 2. : hy) * (mask & 4 ? 4. : hz));
      }
   }
}

/// Validate the ParamHistFunc in the n-dimensional case, comparing both the
/// BatchMode and the old implementation results to a manually-compute
/// reference result.
TEST(ParamHistFunc, ValidateND)
{

   // Define the number of bins in each dimension
   std::array<std::size_t, 3> nbins{{11, 32, 8}};
   std::size_t nbinstot = nbins[0] * nbins[1] * nbins[2];

   // The bin mltiplication factors to look up the right parameters
   std::array<std::size_t, 3> binMult{{1, nbins[0], nbins[0] * nbins[1]}};

   // Create the variables and set their bin numbers. The range is tweaked
   // such that each integer values falls in a different bin, starting from
   // zero.
   RooRealVar x{"x", "x", -0.5, nbins[0] - 0.5};
   RooRealVar y{"y", "y", -0.5, nbins[1] - 0.5};
   RooRealVar z{"z", "z", -0.5, nbins[2] - 0.5};
   RooArgSet vars{x, y, z};
   for (std::size_t i = 0; i < nbins.size(); ++i) {
      static_cast<RooRealVar &>(*vars[i]).setBins(nbins[i]);
   }

   // Simple set of parameters that just return their index in the parameter
   // list
   RooArgList params;
   for (std::size_t i = 0; i < nbinstot; ++i) {
      params.add(RooFit::RooConst(i));
   }

   ParamHistFunc paramHistFunc{"phf", "phf", vars, params};

   std::size_t nEntries = 100;

   RooDataSet data{"data", "data", vars};
   std::vector<double> resultsRef(nEntries);
   std::vector<double> resultsScalar(nEntries);

   // Do some things in one go:
   //   * assign random integer values to each variable in each iteration
   //   * fill the dataset used for batched evaluation
   //   * compute the reference result manually
   //   * compute the result with the ParamHistFunc without BatchMode
   for (std::size_t i = 0; i < nEntries; ++i) {
      for (std::size_t iVar = 0; iVar < vars.size(); ++iVar) {
         auto var = static_cast<RooRealVar *>(vars[iVar]);
         var->setVal(int(RooRandom::uniform() * nbins[iVar]));
      }
      data.add(vars);
      resultsRef[i] = binMult[0] * x.getVal() + binMult[1] * y.getVal() + binMult[2] * z.getVal();
      resultsScalar[i] = paramHistFunc.getVal();
   }

   // Get the results in BatchMode using the dataset
   std::unique_ptr<RooAbsReal> clone = RooFit::Detail::compileForNormSet<RooAbsReal>(paramHistFunc, *data.get());
   RooFit::Evaluator evaluator(*clone);
   std::stack<std::vector<double>> vectorBuffers;
   auto dataSpans = RooFit::BatchModeDataHelpers::getDataSpans(data, "", nullptr, /*skipZeroWeights=*/true,
                                                               /*takeGlobalObservablesFromData=*/false, vectorBuffers);
   for (auto const &item : dataSpans) {
      evaluator.setInput(item.first->GetName(), item.second, false);
   }
   std::span<const double> resultsBatch = evaluator.run();

   // Validate the results
   for (std::size_t i = 0; i < nEntries; ++i) {
      EXPECT_EQ(int(resultsScalar[i]), int(resultsRef[i])) << "Scalar result is not correct!";
      EXPECT_EQ(int(resultsBatch[i]), int(resultsRef[i])) << "BatchMode result is not correct!";
   }
}
