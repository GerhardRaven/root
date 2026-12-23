// Tests for RooAbsReal
// Authors: Stephan Hageboeck, CERN 05/2020
//          Jonas Rembser, CERN 09/2022

#include <RooAbsPdf.h>
#include <RooAddPdf.h>
#include <RooAddition.h>
#include <RooBinning.h>
#include <RooDataSet.h>
#include <RooFit/Evaluator.h>
#include <RooFitResult.h>
#include <RooFormulaVar.h>
#include <RooGaussian.h>
#include <RooGlobalFunc.h>
#include <RooHelpers.h>
#include <RooPolyVar.h>
#include <RooProduct.h>
#include <RooRealVar.h>
#include <RooUniform.h>
#include <RooWorkspace.h>

#include <TFile.h>
#include <TH1.h>
#include <TMath.h>
#include <TTree.h>

#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <memory>
#include <stdexcept>

namespace {
class ChangingPdf final : public RooAbsPdf {
public:
   ChangingPdf(const char *name, RooRealVar &x) : RooAbsPdf(name, ""), _x(x) { addServer(x); }
   TObject *clone(const char *name) const override { return new ChangingPdf(name, _x); }
   bool selfNormalized() const override { return true; }
   const RooArgSet *activeSet() const { return _normSet; }
   bool fail = false;
   bool changeInput = false;
   bool invalidateSelf = false;
   mutable int evaluations = 0;

private:
   double evaluate() const override
   {
      if (fail)
         throw std::runtime_error("evaluation failed");
      const double result = 1. + _x.getVal();
      if (++evaluations == 1) {
         if (changeInput)
            _x.setVal(0.75);
         if (invalidateSelf)
            const_cast<ChangingPdf *>(this)->setValueDirty();
      }
      return result;
   }
   RooRealVar &_x;
};
} // namespace

namespace {
class NestedNormPdf final : public RooAbsPdf {
public:
   NestedNormPdf(RooRealVar &x, RooRealVar &y) : RooAbsPdf("nested", ""), _x(x), _y(y)
   {
      addServer(x);
      addServer(y);
   }
   TObject *clone(const char *) const override { return nullptr; }
   bool active(const RooArgSet &set) const { return isActiveNormSet(&set); }
   const RooArgSet *nested = nullptr;
   enum class Numerator {
      Constant,
      Raw,
      SwitchSet
   };
   Numerator numerator = Numerator::Constant;
   bool failRaw = false;
   bool failIntegral = false;

private:
   double evaluate() const override
   {
      if (_normSet && numerator == Numerator::Raw)
         return getValV(nullptr);
      if (_normSet && numerator == Numerator::SwitchSet)
         getNorm(nested);
      if (!_normSet && nested) {
         getNorm(nested);
         if (failRaw)
            throw std::runtime_error("raw evaluation failed");
      }
      return 1.;
   }
   int getAnalyticalIntegral(RooArgSet &all, RooArgSet &anal, const char *) const override
   {
      if (matchArgs(all, anal, _x))
         return 1;
      return matchArgs(all, anal, _y) ? 2 : 0;
   }
   double analyticalIntegral(int code, const char *range) const override
   {
      if (failIntegral)
         throw std::runtime_error("integral failed");
      const auto &axis = code == 1 ? _x : _y;
      return axis.getMax(range) - axis.getMin(range);
   }
   RooRealVar &_x;
   RooRealVar &_y;
};
} // namespace

TEST(RooAbsReal, NestedNormalizationDuringRawEvaluation)
{
   RooRealVar x("x", "", 0., 2.), y("y", "", 0., 4.);
   RooArgSet X{x}, Y{y};
   for (bool fail : {false, true}) {
      NestedNormPdf pdf(x, y);
      EXPECT_DOUBLE_EQ(pdf.getVal(X), 0.5);
      pdf.nested = &Y;
      pdf.failRaw = fail;
      if (fail) {
         EXPECT_THROW(pdf.getValV(nullptr), std::runtime_error);
      } else {
         EXPECT_DOUBLE_EQ(pdf.getValV(nullptr), 1.);
      }
      EXPECT_DOUBLE_EQ(pdf.getVal(X), 0.5);
      EXPECT_DOUBLE_EQ(pdf.getVal(Y), 0.25);
   }
}

TEST(RooAbsReal, NestedNormalizationDuringNumerator)
{
   RooRealVar x("x", "", 0., 2.), y("y", "", 0., 4.);
   RooArgSet X{x}, Y{y};
   NestedNormPdf pdf(x, y);
   pdf.nested = &Y;
   pdf.numerator = NestedNormPdf::Numerator::Raw;
   pdf.failRaw = true;
   EXPECT_THROW(pdf.getVal(X), std::runtime_error);
   pdf.failRaw = false;
   EXPECT_DOUBLE_EQ(pdf.getVal(X), 0.5);
   EXPECT_TRUE(pdf.active(X));
   EXPECT_DOUBLE_EQ(pdf.getVal(X), 0.5);
   pdf.nested = &X;
   EXPECT_DOUBLE_EQ(pdf.getVal(Y), 0.25);
   EXPECT_TRUE(pdf.active(Y));

   // The nested call can also leave a non-null integral for the wrong set.
   pdf.numerator = NestedNormPdf::Numerator::SwitchSet;
   pdf.nested = &Y;
   EXPECT_DOUBLE_EQ(pdf.getVal(X), 0.5);
   EXPECT_TRUE(pdf.active(X));
}

TEST(RooAbsReal, RangeChangeWithoutActiveNormalization)
{
   RooRealVar x("x", "", 0.1, 0., 1.), y("y", "", 0., 2.);
   RooArgSet X{x}, Y{y};
   x.setRange("quarter", 0., 0.25);
   for (auto setter : {&RooAbsPdf::setNormRange, &RooAbsPdf::setNormRangeOverride}) {
      for (bool fail : {false, true}) {
         SCOPED_TRACE(fail);
         NestedNormPdf pdf(x, y);
         EXPECT_DOUBLE_EQ(pdf.getVal(X), 1.);
         if (fail) {
            pdf.failIntegral = true;
            EXPECT_THROW(pdf.getVal(Y), std::runtime_error);
            pdf.failIntegral = false;
         } else {
            pdf.nested = &Y;
            EXPECT_DOUBLE_EQ(pdf.getValV(nullptr), 1.);
         }
         EXPECT_FALSE(pdf.active(X));
         (pdf.*setter)("quarter");
         EXPECT_DOUBLE_EQ(pdf.getVal(X), 4.);
         (pdf.*setter)(nullptr);
         EXPECT_DOUBLE_EQ(pdf.getVal(X), 1.);
      }
   }
}

TEST(RooAbsReal, RawEvaluationDuringInitialNormalization)
{
   RooRealVar x("x", "", 0., 2.), y("y", "", 0., 4.);
   RooArgSet X{x};
   NestedNormPdf pdf(x, y);
   pdf.forceNumInt(true);
   EXPECT_NEAR(pdf.getVal(X), 0.5, 1.e-12);
   EXPECT_TRUE(pdf.active(X));
}

TEST(RooAbsReal, RetryNormalizationAfterFailedIntegral)
{
   RooRealVar x("x", "", 0., 2.), y("y", "", 0., 4.);
   RooArgSet X{x}, Y{y};
   NestedNormPdf pdf(x, y);
   EXPECT_DOUBLE_EQ(pdf.getVal(X), 0.5);
   pdf.failIntegral = true;
   EXPECT_THROW(pdf.getVal(Y), std::runtime_error);
   pdf.failIntegral = false;
   EXPECT_DOUBLE_EQ(pdf.getVal(Y), 0.25);
   EXPECT_DOUBLE_EQ(pdf.getVal(X), 0.5);
}

TEST(RooAbsReal, StableMixtureAfterNormalization)
{
   RooRealVar x("x", "", 0., -10., 10.), y("y", "", 0., -10., 10.);
   struct CountingGaussian final : RooGaussian {
      using RooGaussian::RooGaussian;
      mutable int calls = 0;
      double getValV(const RooArgSet *obs) const override
      {
         ++calls;
         return RooGaussian::getValV(obs);
      }
   };
   CountingGaussian a("a", "", x, 0., 1.), b("b", "", x, 3., 1.);
   RooRealVar f("f", "", 0.3, 0., 1.);
   RooAddPdf pdf("pdf", "", {a, b}, {f});
   RooArgSet X{x}, XY{x, y};
   for (auto *obs : {&X, &XY, &X}) {
      const double expected = 0.3 * a.getVal(obs) + 0.7 * b.getVal(obs);
      EXPECT_DOUBLE_EQ(pdf.getVal(obs), expected);
      EXPECT_FALSE(pdf.isValueDirty());
      const int calls = a.calls + b.calls;
      EXPECT_GT(calls, 0);
      EXPECT_DOUBLE_EQ(pdf.getVal(obs), expected);
      EXPECT_EQ(a.calls + b.calls, calls);
   }
}

TEST(RooAbsReal, ForcedEvaluationPreservesPendingChange)
{
   for (bool pending : {false, true}) {
      SCOPED_TRACE(pending);
      for (bool global : {false, true}) {
         SCOPED_TRACE(global);
         RooRealVar x("x", "", 1., -5., 5.);
         RooAddition y("y", "", {x});
         EXPECT_DOUBLE_EQ(y.getVal(), 1.);
         // Exercise both an already pending change and a clean cache on entry.
         if (pending)
            x.setVal(2.);
         if (global)
            RooAbsArg::setDirtyInhibit(true);
         else
            y.setOperMode(RooAbsArg::ADirty);
         x.setVal(2.);
         EXPECT_DOUBLE_EQ(y.getVal(), 2.);
         x.setVal(3.);
         if (global)
            RooAbsArg::setDirtyInhibit(false);
         else
            y.setOperMode(RooAbsArg::Auto);
         EXPECT_DOUBLE_EQ(y.getVal(), 3.);
      }
   }
}

TEST(RooAbsReal, ScalarFallbackRestoresOnlyItsServers)
{
   RooRealVar x("x", "", 0.25, 0., 1.);
   ChangingPdf pdf("pdf", x);
   RooAddition outside("outside", "", {x});
   RooFit::Evaluator evaluator{pdf};
   std::array<double, 2> rows{0.5, 0.75};
   evaluator.setInput("x", rows, false);
   x.setOperMode(RooAbsArg::ADirty, false);
   outside.setOperMode(RooAbsArg::AClean);
   auto values = evaluator.run();
   ASSERT_EQ(values.size(), 2u);
   EXPECT_DOUBLE_EQ(values[0], 1.5);
   EXPECT_DOUBLE_EQ(values[1], 1.75);
   EXPECT_DOUBLE_EQ(x.getVal(), 0.25);
   EXPECT_EQ(x.operMode(), RooAbsArg::ADirty);
   EXPECT_EQ(outside.operMode(), RooAbsArg::AClean);
}

TEST(RooAbsReal, InvalidationDuringCoefficientEvaluation)
{
   struct Fraction final : RooAbsReal {
      RooRealVar &f;
      Fraction(RooRealVar &v) : RooAbsReal("fraction", ""), f(v) { addServer(v); }
      TObject *clone(const char *) const override { return nullptr; }
      double evaluate() const override
      {
         const double value = f.getVal();
         if (value == 0.25)
            f.setVal(0.75);
         return value;
      }
   };
   RooRealVar x("x", "", 0., -10., 10.), f("f", "", 0.1, 0., 1.);
   Fraction fraction(f);
   RooGaussian a("a", "", x, 0., 1.), b("b", "", x, 3., 1.);
   RooArgSet obs{x};
   RooAddPdf pdf("pdf", "", {a, b}, {fraction});
   auto expected = [&](double w) { return w * a.getVal(obs) + (1. - w) * b.getVal(obs); };
   EXPECT_DOUBLE_EQ(pdf.getVal(obs), expected(0.1));
   f.setVal(0.25);
   EXPECT_DOUBLE_EQ(pdf.getVal(obs), expected(0.25));
   EXPECT_DOUBLE_EQ(pdf.getVal(obs), expected(0.75));
}

TEST(RooAbsReal, RestoreNormalizationAfterException)
{
   RooRealVar x("x", "", 0.25, 0., 1.);
   RooArgSet obs{x};
   ChangingPdf pdf("pdf", x);
   EXPECT_DOUBLE_EQ(pdf.getVal(obs), 1.25);
   ASSERT_EQ(pdf.activeSet(), &obs);
   pdf.fail = true;
   EXPECT_THROW(pdf.getValV(nullptr), std::runtime_error);
   EXPECT_EQ(pdf.activeSet(), &obs);
   pdf.fail = false;
   x.setVal(0.75);
   EXPECT_DOUBLE_EQ(pdf.getVal(obs), 1.75);
}

TEST(RooAbsReal, InvalidationDuringEvaluation)
{
   RooRealVar x("x", "", 0.25, 0., 1.);
   RooArgSet obs{x};
   ChangingPdf pdf("pdf", x), sibling("sibling", x);
   EXPECT_DOUBLE_EQ(sibling.getVal(obs), 1.25);
   pdf.changeInput = true;
   EXPECT_DOUBLE_EQ(pdf.getVal(obs), 1.25);
   EXPECT_DOUBLE_EQ(pdf.getVal(obs), 1.75);
   EXPECT_DOUBLE_EQ(pdf.getVal(obs), 1.75);
   EXPECT_EQ(pdf.evaluations, 2);
   EXPECT_TRUE(sibling.isValueDirty());
   EXPECT_DOUBLE_EQ(sibling.getVal(obs), 1.75);
}

TEST(RooAbsReal, InvalidationWithoutClients)
{
   RooRealVar x("x", "", 0.25, 0., 1.);
   RooArgSet obs{x};
   ChangingPdf pdf("pdf", x);
   pdf.invalidateSelf = true;
   for (int i = 0; i < 3; ++i)
      EXPECT_DOUBLE_EQ(pdf.getVal(obs), 1.25);
   EXPECT_EQ(pdf.evaluations, 2);
}

TEST(RooAbsReal, RetryAfterEvaluationThrows)
{
   struct Retry : RooAbsReal {
      Retry(RooRealVar &x) : RooAbsReal("retry", "") { addServer(x); }
      TObject *clone(const char *) const override { return nullptr; }
      mutable int calls = 0;
      double evaluate() const override
      {
         if (++calls == 1)
            throw std::runtime_error("first evaluation failed");
         return 42.;
      }
   };
   RooRealVar x("x", "", 0., 1.);
   Retry retry(x);
   EXPECT_THROW(retry.getVal(), std::runtime_error);
   EXPECT_DOUBLE_EQ(retry.getVal(), 42.);
   EXPECT_DOUBLE_EQ(retry.getVal(), 42.);
   EXPECT_EQ(retry.calls, 2);
}

TEST(RooAbsReal, MixedShapeAndValuePaths)
{
   struct Node : RooAbsReal {
      Node(const char *name, RooAbsArg &arg, bool value) : RooAbsReal(name, "") { addServer(arg, value, !value); }
      TObject *clone(const char *) const override { return nullptr; }
      double evaluate() const override { return 1.; }
   };
   for (bool valueFirst : {false, true}) {
      RooRealVar x("x", "", 0., 1.);
      Node left("left", x, false), right("right", x, false);
      Node join("join", left, valueFirst);
      join.addServer(right, !valueFirst, valueFirst);
      Node top("top", join, true);
      join.isValueOrShapeDirtyAndClear();
      top.isValueOrShapeDirtyAndClear();
      x.setShapeDirty();
      EXPECT_TRUE(join.isShapeDirty());
      EXPECT_TRUE(join.isValueDirty());
      EXPECT_TRUE(top.isValueDirtyAndClear());
      x.setShapeDirty();
      EXPECT_TRUE(top.isValueDirty());
   }
}

namespace {
struct DirtyProbe final : RooAbsReal {
   explicit DirtyProbe(const char *name) : RooAbsReal(name, "") {}
   TObject *clone(const char *) const override { return nullptr; }
   double evaluate() const override { return 1.; }
   void reset() { clearValueAndShapeDirty(); }
   unsigned state() const { return unsigned(_valueDirty) + 2 * unsigned(_shapeDirty); }
};
} // namespace

// Construct dependencies in either order. Compute expected results by gathering
// inputs in topological order, independently of RooFit's recursive notification.
TEST(RooAbsReal, DirtyPropagationOnFourNodeGraphs)
{
   constexpr unsigned value = 1, shape = 2;
   // Six possible forward edges, each absent, value, shape or both.
   for (unsigned graph = 0; graph < 4096; ++graph) {
      for (bool reverse : {false, true}) {
         DirtyProbe a("a"), b("b"), c("c"), d("d");
         std::array<DirtyProbe *, 4> nodes{&a, &b, &c, &d};
         unsigned edge[4][4]{};
         unsigned packed = graph;
         for (int j = 1; j < 4; ++j)
            for (int i = 0; i < j; ++i) {
               edge[i][j] = packed & 3;
               packed >>= 2;
            }
         for (int k = 1; k < 4; ++k) {
            int j = reverse ? 4 - k : k;
            for (int i = 0; i < j; ++i)
               if (auto e = edge[i][j])
                  nodes[j]->addServer(*nodes[i], e & value, e & shape);
         }
         for (unsigned blocked = 0; blocked < 16; ++blocked) {
            for (int j = 0; j < 4; ++j)
               nodes[j]->setOperMode((blocked >> j) & 1 ? RooAbsArg::AClean : RooAbsArg::Auto);
            for (unsigned request : {value, shape, value | shape}) {
               for (auto *n : nodes)
                  n->reset();
               if (request & value)
                  a.setValueDirty();
               if (request & shape)
                  a.setShapeDirty();
               unsigned expected[4]{request};
               for (int j = 0; j < 4; ++j) {
                  for (int i = 0; i < j; ++i) {
                     const auto incoming = edge[i][j] & expected[i];
                     if (incoming & value)
                        expected[j] |= value;
                     if (incoming & shape)
                        expected[j] |= value | shape;
                  }
                  if ((blocked >> j) & 1)
                     expected[j] &= ~value;
                  ASSERT_EQ(nodes[j]->state(), expected[j])
                     << "graph=" << graph << " reverse=" << reverse << " blocked=" << blocked << " request=" << request
                     << " node=" << j;
               }
            }
         }
      }
   }
}

// ROOT-6882: Cannot read from ULong64_t branches.
TEST(RooAbsReal, ReadFromTree)
{
   RooRealVar x("ULong64Branch", "xx", 0, 0, 10);
   RooRealVar y("FloatBranch", "yy", 2, 0, 10);
   RooRealVar z("IntBranch", "zz", 2, 0, 10);
   RooRealVar a("DoubleBranch", "aa", 2, 0, 10);

   TFile theFile("testRooAbsReal_1.root", "READ");
   ASSERT_TRUE(theFile.IsOpen());

   TTree *tree = nullptr;
   theFile.GetObject("tree", tree);
   ASSERT_NE(tree, nullptr);

   tree->AddFriend("tree2", "testRooAbsReal_2.root");

   RooHelpers::HijackMessageStream hijack(RooFit::INFO, RooFit::DataHandling);

   RooDataSet data("data", "data", {x, y, z, a}, RooFit::Import(*tree));
   ASSERT_EQ(data.numEntries(), 4);

   EXPECT_DOUBLE_EQ(data.moment(x, 1), (1. + 3. + 3. + 7.) / 4.) << "ULong64Branch should contain {1, 3, 3, 7}";
   EXPECT_FLOAT_EQ(data.moment(y, 1), (1.f + 0.3f + 0.03f + 0.007f) / 4.f)
      << "FloatBranch should contain {1., 0.3, 0.03, 0.007}";
   EXPECT_DOUBLE_EQ(data.moment(z, 1), (1. + 3. + 3. + 7.) / 4.) << "IntBranch should contain {1, 3, 3, 7}";
   EXPECT_DOUBLE_EQ(data.moment(a, 1), (1. + 0.3 + 0.03 + 0.007) / 4.) << "DoubleBranch should contain {1, 3, 3, 7}";

   const std::string &msgs = hijack.str();
   const char *targetMsg = " will be converted to double precision";
   EXPECT_NE(msgs.find(std::string(x.GetName()) + targetMsg), std::string::npos)
      << "Expect to see INFO messages for conversion of integer branch to double.";
   EXPECT_NE(msgs.find(std::string(y.GetName()) + targetMsg), std::string::npos)
      << "Expect to see INFO messages for conversion of float branch to double.";
   EXPECT_NE(msgs.find(std::string(z.GetName()) + targetMsg), std::string::npos)
      << "Expect to see INFO messages for conversion of integer branch to double.";
   EXPECT_EQ(msgs.find(std::string(a.GetName()) + targetMsg), std::string::npos)
      << "Expect not to see INFO messages for conversion of double branch to double.";
}

/// Check that RooAbsReal::getPropagatedError() works as expected in some
/// corner cases.
TEST(RooAbsReal, ErrorPropagation)
{
   using namespace RooFit;

   RooWorkspace ws;

   ws.factory("Gaussian::gauss1(x[5, 0, 10], mu[5, 0, 10], sigma1[2, 0.1, 10.])");
   ws.factory("Gaussian::gauss2(x[5, 0, 10], mu[5, 0, 10], sigma2[2, 0.1, 10.])");

   RooRealVar &x = *ws.var("x");
   RooRealVar &mu = *ws.var("mu");
   RooAbsPdf &gauss1 = *ws.pdf("gauss1");
   RooAbsPdf &gauss2 = *ws.pdf("gauss2");

   std::unique_ptr<RooDataSet> data{gauss1.generate(x, 1000)};

   std::unique_ptr<RooFitResult> res1{gauss1.fitTo(*data, Save(), PrintLevel(-1))};

   RooArgSet normSet{x};

   x.setError(1.0);
   EXPECT_FLOAT_EQ(x.getPropagatedError(*res1, normSet), 0.0)
      << "Propagating the uncertainties to an unrelated variable should give no uncertainty, even if that variable has "
         "an intrinsic error";

   EXPECT_FLOAT_EQ(mu.getPropagatedError(*res1, normSet), mu.getError())
      << "Propagating the uncertainties to an parameter in the fit result should result in that parameters uncertainty";

   const double err1 = gauss1.getPropagatedError(*res1, normSet);
   const double err2 = gauss2.getPropagatedError(*res1, normSet);
   EXPECT_LE(err2, err1)
      << "When propagating uncertainties to another PDF that is identical to the fit model except for one parameter, "
         "the uncertainty is expected to be smaller because that parameters uncertainty is not considered";
}

// Test that we can get the yield histogram from an extended pdf with
// RooAbsReal::createHistogram() as described in the documentation.
TEST(RooAbsReal, YieldsHistogram)
{
   using namespace RooFit;

   // Define non-uniform boundaries and total yield.
   // Second bin is three times larger than the first
   double totalYield = 150.;
   std::vector<double> boundaries{0., 2.5, 10.};
   int nBins = boundaries.size() - 1;

   // Define variable and binning
   RooRealVar x{"x", "x", boundaries.front(), boundaries.back()};
   RooBinning binning{nBins, boundaries.data()};
   x.setBinning(binning);

   // Create uniform extended pdf (shape doesn't matter for this test)
   RooRealVar totalYieldVar{"total_yield", "", totalYield};
   RooUniform pdf{"pdf", "", x};
   RooAddPdf pdfExt{"pdf_ext", "", pdf, totalYieldVar};

   std::unique_ptr<TH1> yields{pdfExt.createHistogram("hist", x)};

   double c1 = yields->GetBinContent(1);
   double c2 = yields->GetBinContent(2);

   // since the underlying pdf is uniform, the yields are just proportional to
   // the bin widths.
   EXPECT_FLOAT_EQ(c1 * x.getBinWidth(1), c2 * x.getBinWidth(0)) << "relative yield is wrong";
   EXPECT_FLOAT_EQ(c1 + c2, totalYield) << "total yield is wrong";
}

/// The sum and product utility classes (RooFormulaVar, RooPolyVar,
/// RooAddition, RooProduct) used to tailor the parameters of a pdf, checked
/// against directly computed function values. Replaces the former stressRooFit
/// test based on the rf302 tutorial, which compared against stored reference
/// histograms.
TEST(RooAbsReal, UtilityFunctionsToTailorPdfs)
{
   RooRealVar x("x", "x", -5, 5);
   RooRealVar y("y", "y", -5, 5);

   RooRealVar a0("a0", "a0", -1.5, -5, 5);
   RooRealVar a1("a1", "a1", -0.5, -1, 1);
   RooRealVar sigma("sigma", "width of gaussian", 0.5);

   RooFormulaVar fy1("fy_1", "a0-a1*sqrt(10*abs(y))", RooArgSet(y, a0, a1));
   RooPolyVar fy2("fy_2", "fy_2", y, RooArgSet(a0, a1));
   RooAddition fy3("fy_3", "a0+y", RooArgSet(a0, y));
   RooProduct fy4("fy_4", "a1*y", RooArgSet(a1, y));

   RooGaussian model1("model_1", "Gaussian with shifting mean", x, fy1, sigma);
   RooGaussian model2("model_2", "Gaussian with shifting mean", x, fy2, sigma);
   RooGaussian model3("model_3", "Gaussian with shifting mean", x, fy3, sigma);
   RooGaussian model4("model_4", "Gaussian with shifting mean", x, fy4, sigma);

   // Normalized value of a Gaussian pdf in x with mean "mu", truncated to the
   // range of x.
   auto gaussPdfVal = [&](double xVal, double mu) {
      const double sqrt2 = std::sqrt(2.0);
      const double norm = 0.5 * std::sqrt(2. * TMath::Pi()) * sigma.getVal() *
                          (std::erf((x.getMax() - mu) / (sqrt2 * sigma.getVal())) -
                           std::erf((x.getMin() - mu) / (sqrt2 * sigma.getVal())));
      return std::exp(-0.5 * std::pow((xVal - mu) / sigma.getVal(), 2)) / norm;
   };

   RooArgSet normSet{x};

   for (double yVal : {-4.5, -1.2, 0., 0.7, 3.3}) {
      y.setVal(yVal);

      const double mu1 = a0.getVal() - a1.getVal() * std::sqrt(10. * std::abs(yVal));
      const double mu2 = a0.getVal() + a1.getVal() * yVal;
      const double mu3 = a0.getVal() + yVal;
      const double mu4 = a1.getVal() * yVal;

      EXPECT_NEAR(fy1.getVal(), mu1, 1e-12) << "y = " << yVal;
      EXPECT_NEAR(fy2.getVal(), mu2, 1e-12) << "y = " << yVal;
      EXPECT_NEAR(fy3.getVal(), mu3, 1e-12) << "y = " << yVal;
      EXPECT_NEAR(fy4.getVal(), mu4, 1e-12) << "y = " << yVal;

      for (double xVal : {-3., 0., 1.5}) {
         x.setVal(xVal);
         EXPECT_NEAR(model1.getVal(&normSet), gaussPdfVal(xVal, mu1), 1e-9) << "(x, y) = (" << xVal << ", " << yVal << ")";
         EXPECT_NEAR(model2.getVal(&normSet), gaussPdfVal(xVal, mu2), 1e-9) << "(x, y) = (" << xVal << ", " << yVal << ")";
         EXPECT_NEAR(model3.getVal(&normSet), gaussPdfVal(xVal, mu3), 1e-9) << "(x, y) = (" << xVal << ", " << yVal << ")";
         EXPECT_NEAR(model4.getVal(&normSet), gaussPdfVal(xVal, mu4), 1e-9) << "(x, y) = (" << xVal << ", " << yVal << ")";
      }
   }
}

// createIntegral() crashed for functions with a parameterized integral cache
// because of a use-after-move.
TEST(RooAbsReal, ParameterizedIntegralCache)
{
   RooHelpers::LocalChangeMsgLevel changeMsgLvl(RooFit::WARNING);

   RooRealVar x("x", "x", 0, -10, 10);
   RooRealVar mean("mean", "mean", 1, -5, 5);
   RooRealVar sigma("sigma", "sigma", 2, 0.1, 10);
   RooGaussian gauss("gauss", "gauss", x, mean, sigma);

   std::unique_ptr<RooAbsReal> reference{gauss.createIntegral(x)};

   gauss.setParameterizeIntegral(mean);
   std::unique_ptr<RooAbsReal> cached{gauss.createIntegral(x)};

   EXPECT_NEAR(cached->getVal(), reference->getVal(), 1e-6 * reference->getVal());
}
