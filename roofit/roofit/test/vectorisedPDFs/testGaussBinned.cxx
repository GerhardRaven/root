// Author: Stephan Hageboeck, CERN  21 Jan 2020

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

#include <Math/ProbFuncMathCore.h>
#include <RooAbsBinning.h>
#include <RooDataHist.h>
#include <RooFitResult.h>
#include <RooGaussian.h>
#include <RooHelpers.h>
#include <RooRandom.h>
#include <RooRealVar.h>

#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <memory>

class MyTimer {
public:
   MyTimer(std::string &&name)
      : m_name(name), m_startTime(clock()), m_endTime(0), m_steadyStart(std::chrono::steady_clock::now())
   {
   }

   clock_t diffTime() const { return clock() - m_startTime; }

   void interval()
   {
      m_endTime = clock();
      m_steadyEnd = std::chrono::steady_clock::now();
   }

   void print(std::ostream &str)
   {
      clock_t diff = m_endTime - m_startTime;
      std::chrono::duration<double> diffSteady = m_steadyEnd - m_steadyStart;
      str << "\n"
          << "Timer '" << m_name << "':\t" << double(diff) / CLOCKS_PER_SEC << "s (CPU) " << diffSteady.count()
          << "s (wall)" << std::endl;
   }

private:
   std::string m_name;
   clock_t m_startTime;
   clock_t m_endTime;
   std::chrono::time_point<std::chrono::steady_clock> m_steadyStart;
   std::chrono::time_point<std::chrono::steady_clock> m_steadyEnd;
};

std::ostream &operator<<(std::ostream &str, MyTimer &timer)
{
   timer.interval();
   timer.print(str);
   return str;
}

class GaussBinnedFit : public testing::TestWithParam<RooFit::EvalBackend::Value> {
public:
   void SetUp() override { RooRandom::randomGenerator()->SetSeed(10); }

   RooRealVar x{"x", "x", 0, -10, 10};
   RooRealVar m{"m", "m", 1., -10., 10};
   RooRealVar s{"s", "s", 1.5, 0.01, 10};

   RooGaussian gaus{"gaus", "gaus", x, m, s};
};

TEST_P(GaussBinnedFit, BatchFit)
{

   using namespace RooFit;

   x.setBins(50);
   std::unique_ptr<RooDataHist> dataHist(gaus.generateBinned(x, 10000));

   const auto evalBackend = GetParam();
   m.setVal(-1.);
   s.setVal(3.);
   MyTimer timer(evalBackend == EvalBackend::Value::Cpu ? "BatchBinned" : "ScalarBinned");
   gaus.fitTo(*dataHist, EvalBackend(evalBackend), PrintLevel(-1));
   timer.interval();
   std::cout << timer << std::endl;
   EXPECT_NEAR(m.getVal(), 1., m.getError());
   EXPECT_NEAR(s.getVal(), 1.5, s.getError());
}

TEST_P(GaussBinnedFit, BatchFitFineBins)
{
   using namespace RooFit;
   constexpr double mean = 1.;
   constexpr double sigma = 4.;
   constexpr double events = 20000.;
   x.setBins(1000);

   // Use exact bin probabilities for the truncated Gaussian, independent of
   // the bin-centre approximation in the fit and of random fluctuations.
   RooDataHist data("data", "", RooArgList{x});
   auto cdf = [](double edge) { return ROOT::Math::normal_cdf(edge, sigma, mean); };
   const double norm = cdf(x.getMax()) - cdf(x.getMin());
   const auto &bins = x.getBinning();
   for (int i = 0; i < data.numEntries(); ++i) {
      const double weight = events * (cdf(bins.binHigh(i)) - cdf(bins.binLow(i))) / norm;
      data.set(i, weight, std::sqrt(weight));
   }

   m.setVal(-1.);
   s.setVal(3.);
   std::unique_ptr<RooFitResult> fit{
      gaus.fitTo(data, EvalBackend(GetParam()), Save(), PrintLevel(-1), SumW2Error(false))};
   ASSERT_TRUE(fit);
   ASSERT_EQ(fit->status(), 0);
   EXPECT_EQ(fit->covQual(), 3);
   EXPECT_NEAR(m.getVal(), mean, 0.01 * m.getError());
   EXPECT_NEAR(s.getVal(), sigma, 0.01 * s.getError());
}

INSTANTIATE_TEST_SUITE_P(RunFits, GaussBinnedFit, testing::Values(RooFit::EvalBackend::Value::Cpu));

// TODO Test a batch fit that uses categories once categories can be passed through the batch interface.
