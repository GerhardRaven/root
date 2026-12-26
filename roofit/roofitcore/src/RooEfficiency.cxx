/*****************************************************************************
 * Project: RooFit                                                           *
 * Package: RooFitCore                                                       *
 * @(#)root/roofitcore:$Id$
 * Authors:                                                                  *
 *   WV, Wouter Verkerke, UC Santa Barbara, verkerke@slac.stanford.edu       *
 *   DK, David Kirkby,    UC Irvine,         dkirkby@uci.edu                 *
 *                                                                           *
 * Copyright (c) 2000-2005, Regents of the University of California          *
 *                          and Stanford University. All rights reserved.    *
 *                                                                           *
 * Redistribution and use in source and binary forms,                        *
 * with or without modification, are permitted according to the terms        *
 * listed in LICENSE (http://roofit.sourceforge.net/license.txt)             *
 *****************************************************************************/

/**
\file RooEfficiency.cxx
\class RooEfficiency
\ingroup Roofitcore

A PDF helper class to fit efficiencies parameterized
by a supplied function F.

Given a dataset with a category C that determines if a given
event is accepted or rejected for the efficiency to be measured,
this class evaluates as F if C is 'accept' and as (1-F) if
C is 'reject'. Values of F below 0 and above 1 are clipped.
F may have an arbitrary number of dependents and parameters
**/

#include "RooEfficiency.h"

#include <RooFit/Detail/MathFuncs.h>
#include <RooFit/EvalContext.h>

////////////////////////////////////////////////////////////////////////////////
/// Construct an N+1 dimensional efficiency p.d.f from an N-dimensional efficiency
/// function and a category cat with two states (0,1) that indicate if a given
/// event should be counted as rejected or accepted respectively

RooEfficiency::RooEfficiency(const char *name, const char *title, const RooAbsReal& effFunc, const RooAbsCategory& cat, const char* sigCatName) :
  RooAbsPdf(name,title),
  _cat("cat","Signal/Background category",this,(RooAbsCategory&)cat),
  _effFunc("effFunc","Efficiency modeling function",this,(RooAbsReal&)effFunc),
  _sigCatName(sigCatName)
{
}



////////////////////////////////////////////////////////////////////////////////
/// Copy constructor

RooEfficiency::RooEfficiency(const RooEfficiency& other, const char* name) :
  RooAbsPdf(other, name),
  _cat("cat",this,other._cat),
  _effFunc("effFunc",this,other._effFunc),
  _sigCatName(other._sigCatName)
{
}

////////////////////////////////////////////////////////////////////////////////
/// Calculate the raw value of this p.d.f which is the effFunc
/// value if cat==1 and it is (1-effFunc) if cat==0

double RooEfficiency::evaluate() const
{
   const int sigCatIndex = _cat->lookupIndex(_sigCatName.Data());
   return RooFit::Detail::MathFuncs::efficiency(_effFunc, _cat, sigCatIndex);
}

void RooEfficiency::doEval(RooFit::EvalContext &ctx) const
{
   const int accepted = _cat->lookupIndex(_sigCatName.Data());
   auto const eff = ctx.at(_effFunc);
   auto const cat = ctx.at(_cat);
   auto out = ctx.output();
   for (std::size_t i = 0; i < out.size(); ++i) {
      const auto index = static_cast<int>(cat[cat.size() == 1 ? 0 : i]);
      out[i] = RooFit::Detail::MathFuncs::efficiency(eff[eff.size() == 1 ? 0 : i], index, accepted);
   }
}

std::unique_ptr<RooAbsArg>
RooEfficiency::compileForNormSet(RooArgSet const &normSet, RooFit::Detail::CompileContext &ctx) const
{
   // Over the full binary category the two terms are p and 1-p. Compiling
   // their unit integral would repeat the normalization for every event.
   if (normSet.size() == 1 && normSet.contains(cat()) && !normRange() && _normRangeOverride.IsNull() &&
       cat().isFundamental() && cat().numTypes() == 2 && cat().hasLabel(sigCatName()) && !effFunc().dependsOn(cat())) {
      return RooAbsReal::compileForNormSet(normSet, ctx);
   }
   return RooAbsPdf::compileForNormSet(normSet, ctx);
}

int RooEfficiency::getAnalyticalIntegral(RooArgSet &allVars, RooArgSet &analVars, const char * /*rangeName*/) const
{
   return matchArgs(allVars, analVars, _cat) ? 1 : 0;
}

double RooEfficiency::analyticalIntegral(int /*code*/, const char * /*rangeName*/) const
{
   return 1.0;
}
