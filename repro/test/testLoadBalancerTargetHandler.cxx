// Tests for LoadBalancerTargetHandler's ordering and settings: the weighted random and round robin
// orders, and parsing the failover code list and the policy name.  How the handler drives a request
// through its targets is covered by the load balancer tests in tfm/repro/sanityTests.cxx.

#include "repro/monkeys/LoadBalancerTargetHandler.hxx"
#include "rutil/Data.hxx"

#include <algorithm>
#include <iostream>
#include <random>
#include <set>
#include <vector>

using namespace resip;
using namespace repro;

namespace
{

int gFailures = 0;

#define CHECK(cond) \
   do { \
      if(!(cond)) \
      { \
         gFailures++; \
         std::cerr << __FILE__ << ":" << __LINE__ << ": check failed: " #cond << std::endl; \
      } \
   } while(0)

bool
isPermutation(const std::vector<size_t>& order, size_t count)
{
   std::vector<size_t> sorted(order);
   std::sort(sorted.begin(), sorted.end());
   if(sorted.size() != count)
   {
      return false;
   }
   for(size_t i = 0; i < count; ++i)
   {
      if(sorted[i] != i)
      {
         return false;
      }
   }
   return true;
}

void
testWeightedRandomOrder()
{
   std::mt19937 random(12345);

   CHECK(LoadBalancerTargetHandler::weightedRandomOrder(std::vector<int>(), random).empty());
   std::vector<size_t> single = LoadBalancerTargetHandler::weightedRandomOrder(std::vector<int>(1, 1000), random);
   CHECK(single.size() == 1 && single[0] == 0);

   // Every target once; targets with no weight (q=0) only after all the others
   std::vector<int> weights;
   weights.push_back(1000);
   weights.push_back(0);
   weights.push_back(500);
   weights.push_back(0);
   weights.push_back(1);
   for(int run = 0; run < 200; ++run)
   {
      const std::vector<size_t> order = LoadBalancerTargetHandler::weightedRandomOrder(weights, random);
      CHECK(isPermutation(order, weights.size()));
      std::set<size_t> firstThree(order.begin(), order.begin() + 3);
      CHECK(firstThree.count(0) && firstThree.count(2) && firstThree.count(4));
   }

   // Equal weights (all q=1.0): each target comes first about as often as the others
   const int runs = 30000;
   std::vector<int> firsts(3, 0);
   for(int run = 0; run < runs; ++run)
   {
      firsts[LoadBalancerTargetHandler::weightedRandomOrder(std::vector<int>(3, 1000), random)[0]]++;
   }
   for(size_t i = 0; i < firsts.size(); ++i)
   {
      CHECK(firsts[i] > runs * 0.30 && firsts[i] < runs * 0.37);
   }

   // A target with 3 times the weight (q=0.75 against q=0.25) comes first about 3 times as often
   std::vector<int> unequal;
   unequal.push_back(750);
   unequal.push_back(250);
   int heavyFirst = 0;
   for(int run = 0; run < runs; ++run)
   {
      if(LoadBalancerTargetHandler::weightedRandomOrder(unequal, random)[0] == 0)
      {
         ++heavyFirst;
      }
   }
   CHECK(heavyFirst > runs * 0.72 && heavyFirst < runs * 0.78);

   // Only targets with no weight: a random order of all of them
   std::vector<int> firstsOfZeros(3, 0);
   for(int run = 0; run < runs; ++run)
   {
      const std::vector<size_t> order = LoadBalancerTargetHandler::weightedRandomOrder(std::vector<int>(3, 0), random);
      CHECK(isPermutation(order, 3));
      firstsOfZeros[order[0]]++;
   }
   for(size_t i = 0; i < firstsOfZeros.size(); ++i)
   {
      CHECK(firstsOfZeros[i] > runs * 0.30 && firstsOfZeros[i] < runs * 0.37);
   }
}

void
testRoundRobinOrder()
{
   CHECK(LoadBalancerTargetHandler::roundRobinOrder(0, 7).empty());

   std::vector<size_t> order = LoadBalancerTargetHandler::roundRobinOrder(3, 0);
   CHECK(order.size() == 3 && order[0] == 0 && order[1] == 1 && order[2] == 2);

   // Each request starts one further along, wrapping around
   order = LoadBalancerTargetHandler::roundRobinOrder(3, 1);
   CHECK(order.size() == 3 && order[0] == 1 && order[1] == 2 && order[2] == 0);
   order = LoadBalancerTargetHandler::roundRobinOrder(3, 5);
   CHECK(order.size() == 3 && order[0] == 2 && order[1] == 0 && order[2] == 1);

   // A target added or removed between requests just changes where the rotation is
   order = LoadBalancerTargetHandler::roundRobinOrder(2, 5);
   CHECK(order.size() == 2 && order[0] == 1 && order[1] == 0);
}

void
testDemotedLast()
{
   CHECK(LoadBalancerTargetHandler::demotedLast(std::vector<size_t>(), std::vector<uint64_t>(), std::vector<bool>()).empty());

   // Nothing demoted: the order is kept
   std::vector<size_t> order = { 2, 0, 3, 1 };
   std::vector<uint64_t> since(4, 0);
   std::vector<bool> silent(4, false);
   std::vector<size_t> result = LoadBalancerTargetHandler::demotedLast(order, since, silent);
   CHECK(result == order);

   // The others keep their order; the demoted ones go last, oldest demotion first
   since[0] = 300;
   since[2] = 100;
   result = LoadBalancerTargetHandler::demotedLast(order, since, silent);
   CHECK(result.size() == 4 && result[0] == 3 && result[1] == 1 && result[2] == 2 && result[3] == 0);

   // Demoted at the same time: they keep their order
   since[2] = 300;
   result = LoadBalancerTargetHandler::demotedLast(order, since, silent);
   CHECK(result.size() == 4 && result[0] == 3 && result[1] == 1 && result[2] == 2 && result[3] == 0);

   // All demoted: by demotion only
   since = { 40, 30, 20, 10 };
   result = LoadBalancerTargetHandler::demotedLast(order, since, silent);
   CHECK(result.size() == 4 && result[0] == 3 && result[1] == 2 && result[2] == 1 && result[3] == 0);

   // Silent ones after those that answered, however old: a busy node demoted again on every 486 must
   // not fall behind a frozen one
   silent[3] = true;  // demoted longest ago, but silent
   result = LoadBalancerTargetHandler::demotedLast(order, since, silent);
   CHECK(result.size() == 4 && result[0] == 2 && result[1] == 1 && result[2] == 0 && result[3] == 3);
   silent[0] = true;
   result = LoadBalancerTargetHandler::demotedLast(order, since, silent);
   CHECK(result.size() == 4 && result[0] == 2 && result[1] == 1 && result[2] == 3 && result[3] == 0);
}

void
testParseCodeList()
{
   std::set<int> codes;
   CHECK(LoadBalancerTargetHandler::parseCodeList("408,430,480,486,500-599", codes));
   CHECK(codes.size() == 4 + 100);
   CHECK(codes.count(408) && codes.count(430) && codes.count(480) && codes.count(486));
   CHECK(codes.count(500) && codes.count(503) && codes.count(599));
   CHECK(!codes.count(488) && !codes.count(403) && !codes.count(404) && !codes.count(600) && !codes.count(200));

   // Spaces and empty items are allowed
   CHECK(LoadBalancerTargetHandler::parseCodeList(" 486 , ,503-504 ", codes));
   CHECK(codes.size() == 3 && codes.count(486) && codes.count(503) && codes.count(504));

   CHECK(LoadBalancerTargetHandler::parseCodeList("", codes));
   CHECK(codes.empty());

   // Bad items are reported and left out; the good ones are kept
   CHECK(!LoadBalancerTargetHandler::parseCodeList("486,abc", codes));
   CHECK(codes.size() == 1 && codes.count(486));
   CHECK(!LoadBalancerTargetHandler::parseCodeList("700", codes));
   CHECK(codes.empty());
   CHECK(!LoadBalancerTargetHandler::parseCodeList("599-500", codes));
   CHECK(codes.empty());
   CHECK(!LoadBalancerTargetHandler::parseCodeList("500-", codes));
   CHECK(!LoadBalancerTargetHandler::parseCodeList("4860", codes));
   CHECK(!LoadBalancerTargetHandler::parseCodeList("-486", codes));
   CHECK(!LoadBalancerTargetHandler::parseCodeList("500-599x", codes));
   CHECK(!LoadBalancerTargetHandler::parseCodeList("500--599", codes));
   CHECK(codes.empty());
}

void
testParsePolicy()
{
   LoadBalancerTargetHandler::Policy policy = LoadBalancerTargetHandler::RoundRobin;
   CHECK(LoadBalancerTargetHandler::parsePolicy("WeightedRandom", policy));
   CHECK(policy == LoadBalancerTargetHandler::WeightedRandom);
   CHECK(LoadBalancerTargetHandler::parsePolicy("roundrobin", policy));
   CHECK(policy == LoadBalancerTargetHandler::RoundRobin);
   // An unknown name falls back to WeightedRandom
   CHECK(!LoadBalancerTargetHandler::parsePolicy("LeastPending", policy));
   CHECK(policy == LoadBalancerTargetHandler::WeightedRandom);
}

}

int main()
{
   testWeightedRandomOrder();
   testRoundRobinOrder();
   testDemotedLast();
   testParseCodeList();
   testParsePolicy();

   if(gFailures)
   {
      std::cerr << gFailures << " check(s) failed" << std::endl;
      return 1;
   }
   std::cerr << "All OK" << std::endl;
   return 0;
}

/* ====================================================================
 *
 * Copyright (c) 2026, SIP Spectrum, Inc. https://www.sipspectrum.com
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 *
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 *
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in
 *    the documentation and/or other materials provided with the
 *    distribution.
 *
 * 3. Neither the name of the author(s) nor the names of any contributors
 *    may be used to endorse or promote products derived from this software
 *    without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE AUTHOR(S) AND CONTRIBUTORS "AS IS" AND
 * ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED.  IN NO EVENT SHALL THE AUTHOR(S) OR CONTRIBUTORS BE LIABLE
 * FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
 * DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS
 * OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
 * HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT
 * LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY
 * OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF
 * SUCH DAMAGE.
 *
 * ====================================================================
 */
