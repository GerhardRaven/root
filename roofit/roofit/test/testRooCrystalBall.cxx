// Author: Jonas Rembser, CERN  02/2021

#include <RooCBShape.h>
#include <RooCrystalBall.h>
#include <RooDataSet.h>
#include <RooFit/Evaluator.h>
#include <RooFitResult.h>
#include <RooFormulaVar.h>
#include <RooGenericPdf.h>
#include <RooHelpers.h>
#include <RooNumIntConfig.h>
#include <RooPlot.h>
#include <RooRealVar.h>
#include <RooWorkspace.h>

#include <cmath>
#include <iostream>
#include <numeric>
#include <string>
#include <vector>

// You can also validate by comparing with the RooDSCBShape and RooSDSCBShape
// classes that are floating around in the RooFit user community.
// Some commented-out lines are kept on purpose in this test to make this as
// easy as possible.
//
// #include "RooDSCBShape.h"
// #include "RooSDSCBShape.h"

#include "gtest/gtest.h"

TEST(RooCrystalBall, BatchEvaluation)
{
   RooRealVar x{"x", "x", -100., 100.};
   RooRealVar mean{"mean", "mean", 0.};
   RooRealVar sigma{"sigma", "sigma", 1., 0.1, 5.};
   RooRealVar sigmaR{"sigmaR", "sigmaR", 2., 0.1, 5.};
   RooRealVar signedAlpha{"signedAlpha", "signedAlpha", 1.5};
   RooRealVar alpha{"alpha", "alpha", 1.5, 0.1, 5.};
   RooRealVar alphaR{"alphaR", "alphaR", 2., 0.1, 5.};
   RooRealVar n{"n", "n", 1., 0.1, 10.};
   RooRealVar nR{"nR", "nR", 4.5, 0.1, 10.};
   RooCrystalBall single{"single", "", x, mean, sigma, signedAlpha, n};
   RooCrystalBall symmetric{"symmetric", "", x, mean, sigma, alpha, n, true};
   RooCrystalBall shared{"shared", "", x, mean, sigma, alpha, n, alphaR, nR};
   RooCrystalBall asymmetric{"asymmetric", "", x, mean, sigma, sigmaR, alpha, n, alphaR, nR};

   // Include the joins and both tails. For a single tail the sign can change per event.
   const std::vector<double> values{-40., -1.5, -0.5, 0., 1.5, 2., 4., 40., -40., 40., -40.};
   const std::vector<double> widths{1., 1., 2., 1., 1., 1., 1., 1., 1., 2., 2.};
   const std::vector<double> alphas{1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, -1.5, -1.5, 1.5};
   for (RooAbsReal *pdf : {&single, &symmetric, &shared, &asymmetric}) {
      SCOPED_TRACE(pdf->GetName());
      EXPECT_TRUE(pdf->canComputeBatchWithCuda());
      std::vector<double> expected;
      for (std::size_t i = 0; i < values.size(); ++i) {
         x.setVal(values[i]);
         sigma.setVal(widths[i]);
         signedAlpha.setVal(alphas[i]);
         expected.push_back(pdf->getVal());
      }
      // Each evaluator needs its own input nodes for the data tokens.
      std::unique_ptr<RooAbsArg> graph{pdf->cloneTree()};
      RooFit::Evaluator evaluator{static_cast<RooAbsReal &>(*graph)};
      evaluator.setInput("x", values, false);
      evaluator.setInput("sigma", widths, false);
      if (pdf == &single)
         evaluator.setInput("signedAlpha", alphas, false);
      auto result = evaluator.run();
      ASSERT_EQ(result.size(), expected.size());
      for (std::size_t i = 0; i < result.size(); ++i)
         EXPECT_NEAR(result[i], expected[i], 1.e-12 * expected[i]) << i;
   }
}

TEST(RooCrystalBall, BatchLikelihood)
{
   RooRealVar x{"x", "x", -30., 30.};
   RooRealVar mean{"mean", "mean", 0., -2., 2.};
   RooRealVar sigma{"sigma", "sigma", 1., 0.1, 5.};
   RooRealVar signedAlpha{"signedAlpha", "signedAlpha", -1.5};
   RooRealVar alpha{"alpha", "alpha", 1.5, 0.1, 5.};
   RooRealVar n{"n", "n", 1., 0.1, 10.};
   RooRealVar alphaR{"alphaR", "alphaR", 2., 0.1, 5.};
   RooRealVar nR{"nR", "nR", 4.5, 0.1, 10.};
   RooCrystalBall single{"single", "", x, mean, sigma, signedAlpha, n};
   RooCrystalBall twoTails{"twoTails", "", x, mean, sigma, alpha, n, alphaR, nR};
   RooArgSet obs{x};
   RooDataSet data{"data", "", obs};
   for (int i = -1000; i <= 1000; ++i) {
      x.setVal(i * 0.01);
      data.add(obs);
   }
   std::vector<RooFit::EvalBackend> backends{RooFit::EvalBackend::Cpu()};
#ifdef ROOFIT_CUDA
   backends.push_back(RooFit::EvalBackend::Cuda());
#endif
   for (auto *pdf : {&single, &twoTails}) {
      for (auto const &backend : backends) {
         std::unique_ptr<RooAbsReal> nll{pdf->createNLL(data, backend)};
         for (double shift : {0., 0.25, -0.5}) {
            mean.setVal(shift);
            double expected = 0.;
            for (int i = 0; i < data.numEntries(); ++i) {
               x.setVal(data.get(i)->getRealValue("x"));
               expected -= std::log(pdf->getVal(&obs));
            }
            EXPECT_NEAR(nll->getVal(), expected, 1.e-10 * expected) << pdf->GetName() << " at " << shift;
         }
      }
   }
}

std::unique_ptr<RooWorkspace> makeWorkspace()
{
   auto ws = std::make_unique<RooWorkspace>();
   ws->factory("CrystalBall::crystalBall(x[0., -200., 200.], "
               "x0[100., -200., 200.], "
               "sigmaL[2., 1.E-6, 100.], "
               "sigmaR[2., 1.E-6, 100.], "
               "aL[1., 1.E-6, 100.], "
               "nL[1., 1.E-6, 100.], "
               "aR[1., 1.E-6, 100.], "
               "nR[1., 1.E-6, 100.])");
   return ws;
}

std::string makeCrystalBallFormulaOnlyLeftTail()
{
   std::string A = "(n/a)**n * exp(-(a**2)/2)";
   std::string B = "n/a - a";
   std::string fL = A + " * (" + B + " - (x - x0) / sigma)**(-n)";
   return std::string("(x - x0) / sigma < -a ? (") + fL + ") : exp(-0.5 * ((x - x0) / sigma)**2)";
}

std::string makeCrystalBallFormulaOnlyRightTail()
{
   std::string A = "(n/a)**n * exp(-(a**2)/2)";
   std::string B = "n/a - a";
   std::string fR = A + " * (" + B + " + (x - x0) / sigma)**(-n)";
   return std::string("(x - x0) / sigma <= a ? exp(-0.5 * ((x - x0) / sigma)**2) : (") + fR + ")";
}

std::string makeCrystalBallFormulaFullySymmetric()
{
   std::string A = "(n/a)**n * exp(-(a**2)/2)";
   std::string B = "n/a - a";
   std::string fL = A + " * (" + B + " - (x - x0) / sigma)**(-n)";
   std::string fR = A + " * (" + B + " + (x - x0) / sigma)**(-n)";
   std::string fC = "exp(-0.5 * ((x - x0) / sigma)**2)";
   return std::string("(x - x0) / sigma < -a ? (") + fL + ") : ((x - x0) / sigma <= a ? (" + fC + ") : (" + fR + ") )";
}

std::string makeCrystalBallFormulaDoubleSided()
{
   std::string AL = "(nL/aL)**nL * exp(-(aL**2)/2)";
   std::string AR = "(nR/aR)**nR * exp(-(aR**2)/2)";
   std::string BL = "nL/aL - aL";
   std::string BR = "nR/aR - aR";
   std::string fL = AL + " * (" + BL + " - (x - x0) / sigma)**(-nL)";
   std::string fR = AR + " * (" + BR + " + (x - x0) / sigma)**(-nR)";
   std::string fC = "exp(-0.5 * ((x - x0) / sigma)**2)";
   return std::string("(x - x0) / sigma < -aL ? (") + fL + ") : ((x - x0) / sigma <= aR ? (" + fC + ") : (" + fR +
          ") )";
}

std::string makeCrystalBallFormula()
{
   std::string AL = "(nL/aL)**nL * exp(-(aL**2)/2)";
   std::string AR = "(nR/aR)**nR * exp(-(aR**2)/2)";
   std::string BL = "nL/aL - aL";
   std::string BR = "nR/aR - aR";
   std::string fL = AL + " * (" + BL + " - (x - x0) / sigmaL)**(-nL)";
   std::string fR = AR + " * (" + BR + " + (x - x0) / sigmaR)**(-nR)";
   std::string fC = "exp(-0.5 * ((x - x0) / (x < x0 ? sigmaL : sigmaR))**2)";
   return std::string("(x - x0) / sigmaL < -aL ? (") + fL + ") : ((x - x0) / sigmaR <= aR ? (" + fC + ") : (" + fR +
          ") )";
}

TEST(RooCrystalBall, SingleTailAndFullySymmetric)
{
   RooRealVar x("x", "x", 0., -200., 200.);
   RooRealVar x0("x0", "x0", 100., -200., 200.);
   RooRealVar sigma("sigma", "sigma", 2., 1.E-6, 100.);
   RooRealVar alpha("a", "a", 1., 1.E-6, 100.);
   RooRealVar n("n", "n", 1., 1.E-6, 100.);

   // To get a right tail we need to flip the sign of alpha
   RooFormulaVar minusAlpha("minusA", "-x[0]", RooArgList(alpha));

   // in the fully symmetric case, we also compare with the old implementation `RooCBShape`
   RooCrystalBall crystalBallOnlyLeftTail("cb1", "cb1", x, x0, sigma, alpha, n);
   RooCrystalBall crystalBallOnlyRightTail("cb2", "cb2", x, x0, sigma, minusAlpha, n);
   RooCrystalBall crystalBallFullySymmetric("cb3", "cb3", x, x0, sigma, alpha, n, true);

   RooCBShape crystalBallOnlyLeftTailOld("cb1Old", "cb3Old", x, x0, sigma, alpha, n);
   RooCBShape crystalBallOnlyRightTailOld("cb2Old", "cb2Old", x, x0, sigma, minusAlpha, n);
   // RooSDSCBShape crystalBallFullySymmetricOld("cb3Old", "cb3Old", x, x0, sigma, alpha, n);

   auto formulaOnlyLeftTail = makeCrystalBallFormulaOnlyLeftTail();
   auto formulaOnlyRightTail = makeCrystalBallFormulaOnlyRightTail();
   auto formulaFullySymmetric = makeCrystalBallFormulaFullySymmetric();

   RooGenericPdf crystalBallOnlyLeftTailRef{"cbBallRef", formulaOnlyLeftTail.c_str(), {x, x0, sigma, alpha, n}};
   RooGenericPdf crystalBallOnlyRightTailRef{"cbBallRef", formulaOnlyRightTail.c_str(), {x, x0, sigma, alpha, n}};
   RooGenericPdf crystalBallFullySymmetricRef{"cbBallRef", formulaFullySymmetric.c_str(), {x, x0, sigma, alpha, n}};

   for (double theX : {-100., -50., -10., -1., 0., 1., 10., 50., 100.}) {
      for (double theX0 : {-100., -10., 0., 10., 20., 30., 100., 150.}) {
         for (double theSigma : {5., 10., 20., 50.}) {
            for (double theAlpha : {0.2, 1., 2., 10.}) {
               for (double theN : {0.2, 1., 2., 10.}) {
                  x = theX;
                  x0 = theX0;
                  sigma = theSigma;
                  alpha = theAlpha;
                  n = theN;

                  EXPECT_FLOAT_EQ(crystalBallOnlyLeftTail.getVal(), crystalBallOnlyLeftTailRef.getVal())
                     << theX << " " << theX0 << " " << theSigma << " " << theAlpha << " " << theN;

                  // Compare left tail only version with RooCBShape which should match
                  EXPECT_FLOAT_EQ(crystalBallOnlyLeftTailOld.getVal(), crystalBallOnlyLeftTailRef.getVal())
                     << theX << " " << theX0 << " " << theSigma << " " << theAlpha << " " << theN;

                  EXPECT_FLOAT_EQ(crystalBallOnlyRightTail.getVal(), crystalBallOnlyRightTailRef.getVal())
                     << theX << " " << theX0 << " " << theSigma << " " << theAlpha << " " << theN;

                  // Compare right tail only version with RooCBShape which should match
                  EXPECT_FLOAT_EQ(crystalBallOnlyRightTailOld.getVal(), crystalBallOnlyRightTailRef.getVal())
                     << theX << " " << theX0 << " " << theSigma << " " << theAlpha << " " << theN;

                  EXPECT_FLOAT_EQ(crystalBallFullySymmetric.getVal(), crystalBallFullySymmetricRef.getVal())
                     << theX << " " << theX0 << " " << theSigma << " " << theAlpha << " " << theN;

                  // Compare fully symmetric version with RooSDSCBShape which should match
                  // EXPECT_FLOAT_EQ(crystalBallFullySymmetricOld.getVal(), crystalBallFullySymmetricRef.getVal())
                  //  << theX << " " << theX0 << " " << theSigma << " " << theAlpha << " " << theN;
               }
            }
         }
      }
   }
}

TEST(RooCrystalBall, DoubleSided)
{
   RooRealVar x("x", "x", 0., -200., 200.);
   RooRealVar x0("x0", "x0", 100., -200., 200.);
   RooRealVar sigma("sigma", "sigma", 2., 1.E-6, 100.);
   RooRealVar aL("aL", "aL", 1., 1.E-6, 100.);
   RooRealVar aR("aR", "aR", 1., 1.E-6, 100.);
   RooRealVar nL("nL", "nL", 1., 1.E-6, 100.);
   RooRealVar nR("nR", "nR", 1., 1.E-6, 100.);

   // in the symmetric Gaussian core case, we also compare with the old implementation `RooDSCBShape`
   RooCrystalBall crystalBall("crystalBall", "crystalBall", x, x0, sigma, aL, nL, aR, nR);
   // RooDSCBShape crystalBallOld("crystalBallOld", "crystalBallOld", x, x0, sigma, aL, nL, aR, nR);

   auto formula = makeCrystalBallFormulaDoubleSided();

   RooGenericPdf crystalBallRef{"crystalBallRef", formula.c_str(), {x, x0, sigma, aL, nL, aR, nR}};

   for (double theX : {-100., -50., -10., -1., 0., 1., 10., 50., 100.}) {
      for (double theX0 : {-100., -10., 0., 10., 20., 30., 100., 150.}) {
         for (double theSigma : {5., 10., 20., 50.}) {
            for (double theAlphaL : {1., 2., 10.}) {
               for (double theNL : {1., 2., 10.}) {
                  for (double theAlphaR : {1., 2., 10.}) {
                     for (double theNR : {1., 2., 10.}) {
                        x = theX;
                        x0 = theX0;
                        sigma = theSigma;
                        aL = theAlphaL;
                        nL = theNL;
                        aR = theAlphaR;
                        nR = theNR;

                        EXPECT_FLOAT_EQ(crystalBall.getVal(), crystalBallRef.getVal())
                           << theX << " " << theX0 << " " << theSigma << " " << theAlphaL << " " << theNL << " "
                           << theAlphaR << " " << theNR;

                        // EXPECT_FLOAT_EQ(crystalBallOld.getVal(), crystalBallRef.getVal())
                        //    << theX << " " << theX0 << " " << theSigma << " " << theAlphaL << " " << theNL << " "
                        //    << theAlphaR << " " << theNR;
                     }
                  }
               }
            }
         }
      }
   }
}

TEST(RooCrystalBall, FullyParametrized)
{
   auto ws = makeWorkspace();
   auto &x = *ws->var("x");
   auto &x0 = *ws->var("x0");
   auto &sigmaL = *ws->var("sigmaL");
   auto &sigmaR = *ws->var("sigmaR");
   auto &aL = *ws->var("aL");
   auto &aR = *ws->var("aR");
   auto &nL = *ws->var("nL");
   auto &nR = *ws->var("nR");
   auto &crystalBall = *ws->pdf("crystalBall");

   auto formula = makeCrystalBallFormula();

   RooGenericPdf crystalBallRef{"crystalBallRef", formula.c_str(), {x, x0, sigmaL, aL, nL, sigmaR, aR, nR}};

   for (double theX : {-100., -50., -10., -1., 0., 1., 10., 50., 100.}) {
      for (double theX0 : {-100., -10., 0., 10., 20., 30., 100., 150.}) {
         for (double theSigmaL : {5., 10., 20., 50.}) {
            for (double theAlphaL : {1., 2., 10.}) {
               for (double theNL : {1., 2., 10.}) {
                  for (double theSigmaR : {5., 10., 20., 50.}) {
                     for (double theAlphaR : {1., 2., 10.}) {
                        for (double theNR : {1., 2., 10.}) {
                           x = theX;
                           x0 = theX0;
                           sigmaL = theSigmaL;
                           aL = theAlphaL;
                           nL = theNL;
                           sigmaR = theSigmaR;
                           aR = theAlphaR;
                           nR = theNR;

                           EXPECT_FLOAT_EQ(crystalBall.getVal(), crystalBallRef.getVal())
                              << theX << " " << theX0 << " " << theSigmaL << " " << theAlphaL << " " << theNL << " "
                              << theSigmaR << " " << theAlphaR << " " << theNR;
                        }
                     }
                  }
               }
            }
         }
      }
   }
}

TEST(RooCrystalBall, Integral)
{
   RooHelpers::LocalChangeMsgLevel chmsglvl{RooFit::WARNING, 0u, RooFit::NumericIntegration, true};

   auto ws = makeWorkspace();
   auto &x = *ws->var("x");
   auto &x0 = *ws->var("x0");
   auto &sigmaL = *ws->var("sigmaL");
   auto &sigmaR = *ws->var("sigmaR");
   auto &aL = *ws->var("aL");
   auto &aR = *ws->var("aR");
   auto &nL = *ws->var("nL");
   auto &nR = *ws->var("nR");
   auto &crystalBall = *ws->pdf("crystalBall");

   x.setRange(-199., 199);

   std::unique_ptr<RooAbsPdf> crystalBallNumInt{static_cast<RooAbsPdf *>(crystalBall.clone())};

   RooNumIntConfig intConfig(*RooAbsReal::defaultIntegratorConfig());
   intConfig.setEpsAbs(1.E-15);
   intConfig.setEpsRel(1.E-12);

   intConfig.getConfigSection("RooIntegrator1D").setRealValue("maxSteps", 100);
   crystalBallNumInt->setIntegratorConfig(intConfig);
   crystalBallNumInt->forceNumInt(true);

   std::unique_ptr<RooAbsReal> integral{crystalBall.createIntegral(x)};
   std::unique_ptr<RooAbsReal> integralRanged{crystalBall.createIntegral(x, "integrationRange")};
   std::unique_ptr<RooAbsReal> numInt{crystalBallNumInt->createIntegral(x)};
   std::unique_ptr<RooAbsReal> numIntRanged{crystalBallNumInt->createIntegral(x, "integrationRange")};

   for (double theX0 : {0.}) {
      for (double theSigmaL : {10., 20.}) {
         for (double theAlphaL : {1.5}) {
            // it's important to have values of nL and nR close to one to hit the log computations
            for (double theNL : {1.0 + 0.9e-05, 0.5}) {
               for (double theSigmaR : {10., 20.}) {
                  for (double theAlphaR : {1., 2.}) {
                     for (double theNR : {1.0 - 0.3e-05, 0.3}) {
                        x0 = theX0;
                        sigmaL = theSigmaL;
                        aL = theAlphaL;
                        nL = theNL;
                        sigmaR = theSigmaR;
                        aR = theAlphaR;
                        nR = theNR;

                        // We want to hit all cases here to completely cover the analytical integral function.
                        // The RooCrystalBall has 4 separate definition regions:
                        //
                        // 1. Gaussian core left
                        // 2. Gaussian core right
                        // 3. left tail
                        // 4. right tail
                        //
                        // It's important that the integration range limits are in all possible combinations of these
                        // regions to cover all branches of the integration code.

                        for (double r1 : {-2., -1.5, -0.5, -0.2, 0.2, 0.5, 1.5, 2.}) {
                           for (double r2 : {-2., -1.5, -0.5, -0.2, 0.2, 0.5, 1.5, 2.}) {
                              if (r2 <= r1) {
                                 continue;
                              }
                              auto xLow = theX0 + (r1 > 0 ? theSigmaR : theSigmaL) * r1;
                              auto xHigh = theX0 + (r1 > 0 ? theSigmaR : theSigmaL) * r2;
                              x.setRange("integrationRange", xLow, xHigh);

                              constexpr double accAnaVsNum = 1.;
                              EXPECT_NEAR(integralRanged->getVal(), numIntRanged->getVal(),
                                          accAnaVsNum / 100. * numIntRanged->getVal())
                                 << "Analytical vs numerical integral"
                                 << " within " << accAnaVsNum << "%. With " << theX0 << " " << theSigmaL << " "
                                 << theAlphaL << " " << theNL << " " << theSigmaR << " " << theAlphaR << " " << theNR
                                 << " integration from " << r1 << " sigma to " << r2 << " sigma" << std::endl;
                           }
                        }

                        if (integral->getVal() > 1.E-9) { // Numerical integral cannot do this
                           constexpr double accAnaVsNum = 3.;
                           EXPECT_NEAR(integral->getVal(), numInt->getVal(),
                                       accAnaVsNum / 100. * numIntRanged->getVal())
                              << "Analytical vs numerical integral (full range) "
                              << " within " << accAnaVsNum << "%. With " << theX0 << " " << theSigmaL << " "
                              << theAlphaL << " " << theNL << " " << theSigmaR << " " << theAlphaR << " " << theNR;
                        }
                     }
                  }
               }
            }
         }
      }
   }
}

TEST(RooCrystalBall, Generator)
{
   RooHelpers::LocalChangeMsgLevel chmsglvl{RooFit::WARNING};

   auto ws = makeWorkspace();
   auto &x = *ws->var("x");
   auto &x0 = *ws->var("x0");
   auto &sigmaL = *ws->var("sigmaL");
   auto &sigmaR = *ws->var("sigmaR");
   auto &aL = *ws->var("aL");
   auto &aR = *ws->var("aR");
   auto &nL = *ws->var("nL");
   auto &nR = *ws->var("nR");
   auto &crystalBall = *ws->pdf("crystalBall");

   ASSERT_FALSE(x0.isConstant());

   x0 = 100.;
   sigmaL = 10.;
   aL = 1.;
   nL = 0.2;
   sigmaR = 20.;
   aR = 1.3;
   nR = 0.1;

   std::unique_ptr<RooPlot> frame{x.frame(RooFit::Title("RooCrystalBall"))};
   std::unique_ptr<RooDataSet> data{crystalBall.generate(x, RooFit::NumEvents(10000))};
   data->plotOn(frame.get());
   crystalBall.plotOn(frame.get(), RooFit::LineColor(kRed), RooFit::LineColor(kDotted));
   crystalBall.fitTo(*data, RooFit::PrintLevel(-1));
   crystalBall.plotOn(frame.get(), RooFit::LineColor(kBlue), RooFit::LineColor(kDashed));
   crystalBall.paramOn(frame.get());

   EXPECT_LT(frame->chiSquare(), 1.);

   x0 = 50.;
   sigmaL = 20.;
   aL = 1.5;
   nL = 0.5;
   sigmaR = 10.;
   aR = 1.0;
   nR = 0.2;

   frame = std::unique_ptr<RooPlot>{x.frame(RooFit::Title("RooCrystalBall"))};
   std::unique_ptr<RooDataSet> data2{crystalBall.generate(x, 10000.)};
   data2->plotOn(frame.get());
   crystalBall.plotOn(frame.get(), RooFit::LineColor(kBlue));
   EXPECT_LT(frame->chiSquare(), 1.);

   auto res = crystalBall.fitTo(*data2, RooFit::Save(), RooFit::PrintLevel(-1));
   crystalBall.plotOn(frame.get(), RooFit::LineColor(kRed), RooFit::LineStyle(kDashed));
   crystalBall.paramOn(frame.get());
   EXPECT_LT(frame->chiSquare(res->floatParsInit().size()), 1.);
}
