// Tests for the RooProdPdf
// Author: Jonas Rembser, CERN, October 2024

#include <RooAddition.h>
#include <RooAddPdf.h>
#include <RooDataSet.h>
#include <RooFitResult.h>
#include <RooFit/EvalContext.h>
#include <RooFormulaVar.h>
#include <RooGaussian.h>
#include <RooHelpers.h>
#include <RooMinimizer.h>
#include <RooProduct.h>
#include <RooRandom.h>
#include <RooRealVar.h>

#include <chrono>
#include <cmath>
#include <deque>
#include <memory>
#include <string>
#include <vector>

#include "gtest_wrapper.h"

using EvalBackendParametrizedTest = RooFitEvalBackendTest;

TEST(RooMinimizer, PropagateThroughDirtyJoin)
{
   RooRealVar x{"x", "", 1., -10., 10.};
   RooAddition left{"left", "", {x}};
   RooAddition right{"right", "", {x}};
   RooAddition join{"join", "", {left, right}};
   RooAddition result{"result", "", {join}};

   EXPECT_DOUBLE_EQ(result.getVal(), 2.);
   x.setVal(2.);
   // A client can clear its flag without evaluating its servers. The next
   // notification must reach it even though the join is still dirty.
   ASSERT_TRUE(result.isValueDirtyAndClear());
   ASSERT_TRUE(join.isValueDirty());
   x.setVal(3.);
   EXPECT_DOUBLE_EQ(result.getVal(), 6.);

   join.setOperMode(RooAbsArg::AClean);
   x.setVal(4.);
   EXPECT_FALSE(result.isValueDirty());
   join.setOperMode(RooAbsArg::Auto);
   x.setVal(5.);
   EXPECT_DOUBLE_EQ(result.getVal(), 10.);
}

namespace {

void checkGaussianFit(RooRealVar &mean, RooAbsReal &node, const std::string &label)
{
   RooRealVar x{"x", "", -20., 20.};
   RooDataSet data{"data", "", {x}};
   for (int i = 0; i < 100; ++i) {
      x.setVal(i % 4 - 1.);
      data.add({x});
   }

   RooGaussian pdf{"pdf", "", x, node, 1.};
   std::unique_ptr<RooAbsReal> nll{pdf.createNLL(data, RooFit::EvalBackend("cpu"))};
   RooMinimizer minimizer{*nll};
   minimizer.setEps(0.001);
   // For 100 unit-width observations with mean 0.5, changing the mean
   // from -1 to +1 lowers the NLL by exactly 100.
   const double initial = nll->getVal();
   mean.setVal(1.);
   EXPECT_NEAR(nll->getVal() - initial, -100., 1.e-9);
   mean.setVal(-1.);
   EXPECT_NEAR(nll->getVal(), initial, 1.e-9);
   using Microseconds = std::chrono::microseconds;
   using Clock = std::chrono::steady_clock;
   // Separate propagation from likelihood evaluation and minimizer setup.
   auto start = Clock::now();
   for (int i = 0; i < 100; ++i)
      mean.setVal(i % 2 ? -1. : 1.);
   auto elapsed = Clock::now() - start;
   testing::Test::RecordProperty(label + "_100_updates_us", std::chrono::duration_cast<Microseconds>(elapsed).count());

   start = Clock::now();
   ASSERT_EQ(minimizer.migrad(), 0);
   ASSERT_EQ(minimizer.hesse(), 0);
   elapsed = Clock::now() - start;
   // Report timing in the GoogleTest XML without a machine-dependent threshold.
   testing::Test::RecordProperty(label + "_fit_us", std::chrono::duration_cast<Microseconds>(elapsed).count());
   EXPECT_NEAR(mean.getVal(), 0.5, 1.e-3);
   EXPECT_NEAR(mean.getError(), 0.1, 1.e-3);
}

} // namespace

TEST(RooMinimizer, NestedDiamondFit)
{
   // Each diamond maps the mean to 0.25 * mean + 0.75 * mean. The likelihood
   // stays the same, but 12 joins give 4096 paths for each parameter change.
   for (int depth : {0, 12}) {
      RooRealVar mean{"mean", "", -1., -5., 5.};
      RooRealVar a{"a", "", 0.25};
      RooRealVar b{"b", "", 0.75};
      RooAbsReal *node = &mean;
      std::deque<RooProduct> branches;
      std::deque<RooAddition> joins;
      for (int i = 0; i < depth; ++i) {
         auto suffix = std::to_string(i);
         auto &left = branches.emplace_back(("left" + suffix).c_str(), "", RooArgSet{*node, a});
         auto &right = branches.emplace_back(("right" + suffix).c_str(), "", RooArgSet{*node, b});
         node = &joins.emplace_back(("sum" + suffix).c_str(), "", RooArgList{left, right});
      }

      checkGaussianFit(mean, *node, depth ? "diamond" : "flat");
   }
}

TEST(RooMinimizer, WideDiamondFit)
{
   // Model a wide parameter dependency in a time-dependent angular fit.
   // Split 64 ways, rejoin in groups of four, then split each partial sum
   // 48 ways. This gives 3072 paths in just two stages, with unchanged mean.
   RooRealVar mean{"mean", "", -1., -5., 5.};
   RooRealVar firstWeight{"firstWeight", "", 1. / 64};
   RooRealVar secondWeight{"secondWeight", "", 1. / 48};
   std::deque<RooProduct> branches;
   std::deque<RooAddition> groups;
   RooArgList terms;
   for (int i = 0; i < 16; ++i) {
      RooArgList inputs;
      for (int j = 0; j < 4; ++j) {
         auto name = "input" + std::to_string(4 * i + j);
         inputs.add(branches.emplace_back(name.c_str(), "", RooArgSet{mean, firstWeight}));
      }
      auto &group = groups.emplace_back(("group" + std::to_string(i)).c_str(), "", inputs);
      for (int j = 0; j < 48; ++j) {
         auto name = "term" + std::to_string(48 * i + j);
         terms.add(branches.emplace_back(name.c_str(), "", RooArgSet{group, secondWeight}));
      }
   }
   RooAddition sum{"sum", "", terms};
   checkGaussianFit(mean, sum, "wide");
}

TEST(RooMinimizer, PreserveExternalClientMode)
{
   struct Observer : RooAddition {
      using RooAddition::RooAddition;
      void operModeHook() override { sawAlwaysDirty |= operMode() == ADirty; }
      bool sawAlwaysDirty = false;
   };

   RooRealVar x{"x", "", -20., 20.};
   RooRealVar mean{"mean", "", -1., -5., 5.};
   RooGaussian pdf{"pdf", "", x, mean, 1.};
   RooDataSet data{"data", "", {x}};
   for (double value : {-1., 0., 1., 2.}) {
      x.setVal(value);
      data.add({x});
   }
   std::unique_ptr<RooAbsReal> nll{pdf.createNLL(data, RooFit::EvalBackend("cpu"))};
   Observer external{"external", "", {mean}};
   EXPECT_DOUBLE_EQ(external.getVal(), -1.);
   RooMinimizer minimizer{*nll};
   minimizer.setEps(0.001);
   ASSERT_EQ(minimizer.migrad(), 0);
   ASSERT_EQ(minimizer.hesse(), 0);
   EXPECT_FALSE(external.sawAlwaysDirty);
   EXPECT_NEAR(mean.getVal(), 0.5, 1.e-3);
   EXPECT_NEAR(mean.getError(), 0.5, 1.e-3);
   EXPECT_DOUBLE_EQ(external.getVal(), mean.getVal());
}

TEST(RooMinimizer, ReuseScalarCoefficientAcrossEvents)
{
   // Count the work done by the compiled clones, not just the original graph.
   struct Coefficient : RooAddition {
      int &calls;
      Coefficient(RooRealVar &mu, int &count) : RooAddition("coefficient", "", {mu}), calls(count) {}
      Coefficient(const Coefficient &other, const char *name) : RooAddition(other, name), calls(other.calls) {}
      TObject *clone(const char *name) const override { return new Coefficient(*this, name); }
      double evaluate() const override
      {
         ++calls;
         return RooAddition::evaluate();
      }
   };

   // Model a batch kernel with a nested scalar integral that depends on fit
   // parameters but not on the event. Only the first read needs to evaluate it.
   struct Gaussian : RooGaussian {
      using RooGaussian::RooGaussian;
      TObject *clone(const char *name) const override { return new Gaussian(*this, name); }
      bool canOutputLogarithm() const override { return false; }
      void doEval(RooFit::EvalContext &ctx) const override
      {
         auto values = ctx.at(x);
         auto output = ctx.output();
         const double width = ctx.at(sigma)[0];
         for (std::size_t i = 0; i < output.size(); ++i) {
            const double delta = (values[i] - getMean().getVal()) / width;
            output[i] = std::exp(-0.5 * delta * delta);
         }
      }
   };

   for (int size : {16, 256}) {
      int calls = 0;
      RooRealVar x{"x", "", -20., 20.};
      RooRealVar mu{"mu", "", -1., -5., 5.};
      Coefficient coefficient{mu, calls};
      Gaussian pdf{"pdf", "", x, coefficient, 1.};
      RooDataSet data{"data", "", {x}};
      for (int i = 0; i < size; ++i) {
         x.setVal(i % 4 - 1.);
         data.add({x});
      }

      std::unique_ptr<RooAbsReal> nll{pdf.createNLL(data, RooFit::EvalBackend("cpu"))};
      RooMinimizer minimizer{*nll};
      minimizer.setEps(0.001);
      calls = 0;
      ASSERT_EQ(minimizer.migrad(), 0);
      ASSERT_EQ(minimizer.hesse(), 0);
      EXPECT_NEAR(mu.getVal(), 0.5, 1.e-3);
      EXPECT_NEAR(mu.getError(), 1. / std::sqrt(size), 1.e-3);

      const int evaluations = minimizer.evalCounter();
      const auto suffix = "_" + std::to_string(size);
      RecordProperty("likelihood_calls" + suffix, evaluations);
      RecordProperty("scalar_evaluations" + suffix, calls);
      EXPECT_GT(calls, 0);
      // Allow one evaluation each for the density and its normalization, not one per event.
      EXPECT_LE(calls, 2 * evaluations);
   }
}

// Unit test corresponding to the rf601 tutorial, but parametrized for the
// different evaluation backends.
TEST_P(EvalBackendParametrizedTest, RF601)
{
   RooRealVar x("x", "x", -20, 20);

   // Model (intentional strong correlations)
   RooRealVar mean("mean", "mean of g1 and g2", 0);
   RooRealVar sigma_g1("sigma_g1", "width of g1", 3, 1.0, 5.0);
   RooGaussian g1("g1", "g1", x, mean, sigma_g1);

   RooRealVar sigma_g2("sigma_g2", "width of g2", 4, 3.0, 6.0);
   RooGaussian g2("g2", "g2", x, mean, sigma_g2);

   RooRealVar frac("frac", "frac", 0.5, 0.0, 1.0);
   RooAddPdf model("model", "model", RooArgList(g1, g2), frac);

   std::unique_ptr<RooDataSet> data{model.generate(x, 1000)};

   std::unique_ptr<RooAbsReal> nll{model.createNLL(*data, RooFit::EvalBackend(_evalBackend))};

   // Reference fit results. We are building them manually in this code in
   // order to avoid binary reference files.
   RooFitResult rRef;
   RooFitResult r2Ref;

   rRef.setInitParList({frac, sigma_g1, sigma_g2});
   r2Ref.setInitParList({frac, sigma_g1});

   {
      RooArgList params{frac, sigma_g1, sigma_g2};
      rRef.setMinNLL(2690.1655479975625);
      std::vector<double> valsRef{0.48732473752392391, 2.7579472102402196, 4.2132158568489011};
      std::vector<double> errorsRef{0.29415767363636769, 0.48854402667226893, 0.47322653666757764};
      std::vector<double> globalCC{0.98208607303266726, 0.94654805382506446, 0.9542122909792754};
      std::vector<double> corrsV{1.0, 0.927913, 0.938339, 0.927913, 1.0, 0.806083, 0.938339, 0.806083, 1.0};
      const std::size_t nParams = params.size();

      RooArgList paramsPostFit;
      params.snapshot(paramsPostFit, false);

      for (std::size_t i = 0; i < nParams; ++i) {
         auto &var = static_cast<RooRealVar &>(paramsPostFit[i]);
         var.setVal(valsRef[i]);
         var.setError(errorsRef[i]);
      }

      rRef.setConstParList(mean);
      rRef.setFinalParList(paramsPostFit);
      TMatrixDSym corrs(nParams);
      TMatrixDSym covs(nParams);
      corrs.SetMatrixArray(corrsV.data());
      rRef.fillCorrMatrix(globalCC, corrs, covs);
   }

   RooMinimizer m(*nll);

   m.setPrintLevel(-1);

   m.migrad();
   m.hesse();

   m.minos(sigma_g2); // Run MINOS on sigma_g2 parameter only

   std::unique_ptr<RooFitResult> r{m.save()};

   // You can manually change the value of a (constant) parameter
   mean = 0.3;

   {
      RooArgList params{frac, sigma_g1};
      r2Ref.setMinNLL(2698.6818728208696);
      std::vector<double> constValsRef{0.3, 4.1869317966930382};
      std::vector<double> constErrorsRef{0.0, 0.0};
      std::vector<double> valsRef{0.45212322018672196, 2.746677666046311};
      std::vector<double> errorsRef{0.11175880034776256, 0.31839226266447529};
      std::vector<double> globalCC{0.84401375662480127, 0.84401375662480116, 0.};
      // clang-format off
      std::vector<double> corrsV{1., 0.84401326379874853, 0,
                                 0.84401326379874853, 1., 0.,
                                 0., 0., 1.};
      // clang-format on

      RooArgList constParams;
      RooArgList{mean, sigma_g2}.snapshot(constParams, false);

      for (std::size_t i = 0; i < constParams.size(); ++i) {
         auto &var = static_cast<RooRealVar &>(constParams[i]);
         var.setVal(constValsRef[i]);
         var.setError(constErrorsRef[i]);
      }

      RooArgList paramsPostFit;
      params.snapshot(paramsPostFit, false);

      for (std::size_t i = 0; i < paramsPostFit.size(); ++i) {
         auto &var = static_cast<RooRealVar &>(paramsPostFit[i]);
         var.setVal(valsRef[i]);
         var.setError(errorsRef[i]);
      }

      r2Ref.setConstParList(constParams);
      r2Ref.setFinalParList(paramsPostFit);
      TMatrixDSym corrs(3);
      TMatrixDSym covs(3);
      corrs.SetMatrixArray(corrsV.data());
      r2Ref.fillCorrMatrix(globalCC, corrs, covs);
   }

   // Rerun MIGRAD,HESSE
   m.migrad();
   m.hesse();

   // Now fix sigma_g2
   sigma_g2.setConstant(true);

   // Rerun MIGRAD,HESSE
   m.migrad();
   m.hesse();

   std::unique_ptr<RooFitResult> r2{m.save()};

   // The tolerance parameter is necessary because not all backends give
   // exactly the same results: when using AD, the final result is slightly
   // different.
   const double tol = 1e-4;

   EXPECT_TRUE(r->isIdentical(rRef, tol, tol));
   EXPECT_TRUE(r2->isIdentical(r2Ref, tol, tol));
}

INSTANTIATE_TEST_SUITE_P(RooMinimizer, EvalBackendParametrizedTest, testing::Values(ROOFIT_EVAL_BACKENDS_WITH_CODEGEN),
                         EvalBackendParamName{});

// Check the vanishing-second-derivative optimization in MnHesse, which is
// driven by the parameter independence information that RooMinimizerFcn
// derives from the computation graph. The covariance matrix from hesse() must
// agree with the analytical one, both when all parameters float and when a
// parameter is fixed after the RooMinimizer was constructed. The latter case
// is a regression test for the translation between Minuit-internal parameter
// indices (which exclude fixed parameters) and the external indices that
// RooMinimizerFcn::secondDerivativeAlwaysVanishes() is defined in.
TEST(RooMinimizer, SecondDerivativeAlwaysVanishesHesse)
{
   RooHelpers::LocalChangeMsgLevel chmsglvl{RooFit::WARNING};

   RooRealVar a("a", "a", 1, -10, 10);
   RooRealVar b("b", "b", 1, -10, 10);
   RooRealVar c("c", "c", 1, -10, 10);

   // Two additive terms: t1 couples (a,c) and t2 couples (b,c), so only the
   // mixed second derivative w.r.t. (a,b) vanishes identically and can be
   // skipped in the numerical Hessian.
   RooFormulaVar t1("t1", "t1", "(a-1)^2 + (a-c)^2 + (c-1)^2", {a, c});
   RooFormulaVar t2("t2", "t2", "(b-c)^2 + (b-1)^2", {b, c});
   RooAddition f("f", "f", {t1, t2});

   auto resetParams = [&]() {
      for (RooRealVar *var : {&a, &b, &c}) {
         var->setVal(0.5);
         var->setError(0.0);
         var->setConstant(false);
      }
   };

   // The function is quadratic, so the finite-difference Hessian is exact up
   // to numerical noise.
   const double tol = 1e-3;

   // All parameters floating: with errorDef = 1, the covariance is 2 * H^-1
   // with H = [[4, 0, -2], [0, 4, -2], [-2, -2, 6]] in the order (a, b, c).
   {
      resetParams();
      RooMinimizer m(f);
      m.setPrintLevel(-1);
      m.migrad();
      m.hesse();
      EXPECT_NEAR(a.getError(), std::sqrt(0.625), tol);
      EXPECT_NEAR(b.getError(), std::sqrt(0.625), tol);
      EXPECT_NEAR(c.getError(), std::sqrt(0.5), tol);
   }

   // With "a" fixed, the reduced Hessian in (b, c) is [[4, -2], [-2, 6]],
   // so the covariance is 2 * H^-1 = [[0.6, 0.2], [0.2, 0.4]]. This must not
   // depend on whether "a" was fixed before or after constructing the
   // minimizer: in the latter case, Minuit's internal parameter indices no
   // longer coincide with the external ones that the vanishing-second-
   // derivative mask is defined in, so wrong bookkeeping would zero out the
   // genuinely non-vanishing (b, c) element here.
   for (bool fixAfterConstruction : {false, true}) {
      resetParams();
      a.setVal(1.0);
      if (!fixAfterConstruction) {
         a.setConstant(true);
      }
      RooMinimizer m(f);
      m.setPrintLevel(-1);
      if (fixAfterConstruction) {
         a.setConstant(true);
      }
      m.migrad();
      m.hesse();
      EXPECT_NEAR(b.getError(), std::sqrt(0.6), tol) << "fixAfterConstruction = " << fixAfterConstruction;
      EXPECT_NEAR(c.getError(), std::sqrt(0.4), tol) << "fixAfterConstruction = " << fixAfterConstruction;
   }
}
