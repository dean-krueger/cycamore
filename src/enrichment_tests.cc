#include <gtest/gtest.h>

#include <algorithm>
#include <sstream>

#include <boost/make_shared.hpp>

#include "facility_tests.h"
#include "toolkit/mat_query.h"
#include "agent_tests.h"
#include "resource_helpers.h"
#include "infile_tree.h"
#include "env.h"

#include "enrichment_tests.h"

using cyclus::QueryResult;
using cyclus::Cond;
using cyclus::CompMap;
using cyclus::Material;
using pyne::nucname::id;

namespace cycamore {

namespace {
constexpr cyclus::Nuc kU235 = 922350000;
constexpr cyclus::Nuc kU238 = 922380000;
constexpr cyclus::Nuc kPu239 = 94239;  // ZAID form used by the converter test.
constexpr cyclus::Nuc kO16 = 80160000;
}  // namespace

Composition::Ptr c_nou235() {
  CompMap m;
  m[kU238] = 1.0;
  return Composition::CreateFromMass(m);
};
Composition::Ptr c_natu1() {
  CompMap m;
  m[kU235] = 0.007;
  m[kU238] = 0.993;
  return Composition::CreateFromMass(m);
};
Composition::Ptr c_natu2() {
  CompMap m;
  m[kU235] = 0.01;
  m[kU238] = 0.99;
  return Composition::CreateFromMass(m);
};
Composition::Ptr c_leu() {
  CompMap m;
  m[kU235] = 0.04;
  m[kU238] = 0.96;
  return Composition::CreateFromMass(m);
};
Composition::Ptr c_heu() {
  CompMap m;
  m[kU235] = 0.20;
  m[kU238] = 0.80;
  return Composition::CreateFromMass(m);
};

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
TEST_F(EnrichmentTest, RequestQty) {
  // this tests verifies that requests for input material are fulfilled
  // without providing any extra

  std::string config =
    "   <feed_commod>natu</feed_commod> "
    "   <feed_recipe>natu1</feed_recipe> "
    "   <product_commod>enr_u</product_commod> "
    "   <tails_commod>tails</tails_commod> "
    "   <max_feed_inventory>1.0</max_feed_inventory> "
    "   <tails_assay>0.003</tails_assay> ";

  int simdur = 1;
  cyclus::MockSim sim(cyclus::AgentSpec
          (":cycamore:Enrichment"), config, simdur);
  sim.AddRecipe("natu1", c_natu1());

  sim.AddSource("natu")
    .recipe("natu1")
    .Finalize();

  int id = sim.Run();

  std::vector<Cond> conds;
  conds.push_back(Cond("Commodity", "==", std::string("natu")));
  QueryResult qr = sim.db().Query("Transactions", &conds);
  Material::Ptr m = sim.GetMaterial(qr.GetVal<int>("ResourceId"));

  // Should be only one transaction into the EF,
  // and it should be exactly 1kg of natu
  EXPECT_EQ(1.0, qr.rows.size());
  EXPECT_NEAR(1.0, m->quantity(), cyclus::CY_NEAR_ZERO) <<
    "matched trade provides the wrong quantity of material";
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
TEST_F(EnrichmentTest, CheckSWUConstraint) {
  // Tests that request for enrichment that exceeds the SWU constraint
  // fulfilled only up to the available SWU.
  // Also confirms that initial_feed flag works.
  // 388 SWU = 10kg 80% enriched HEU from 486kg feed matl

  std::string config =
    "   <feed_commod>natu</feed_commod> "
    "   <feed_recipe>natu1</feed_recipe> "
    "   <product_commod>enr_u</product_commod> "
    "   <tails_commod>tails</tails_commod> "
    "   <tails_assay>0.003</tails_assay> "
    "   <initial_feed>1000</initial_feed> "
    "   <swu_capacity>195</swu_capacity> ";

  int simdur = 1;

  cyclus::MockSim sim(cyclus::AgentSpec
          (":cycamore:Enrichment"), config, simdur);

  sim.AddRecipe("natu1", c_natu1());
  sim.AddRecipe("heu", c_heu());

  sim.AddSink("enr_u")
    .recipe("heu")
    .capacity(10)
    .Finalize();

  int id = sim.Run();

  std::vector<Cond> conds;
  conds.push_back(Cond("Commodity", "==", std::string("enr_u")));
  QueryResult qr = sim.db().Query("Transactions", &conds);
  Material::Ptr m = sim.GetMaterial(qr.GetVal<int>("ResourceId"));

  EXPECT_EQ(1.0, qr.rows.size());
  EXPECT_NEAR(5.0, m->quantity(), 0.1) <<
    "traded quantity exceeds SWU constraint";
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
TEST_F(EnrichmentTest, CheckCapConstraint) {
  // Tests that a request for more material than is available in
  // inventory is partially filled with only the inventory quantity.

  std::string config =
    "   <feed_commod>natu</feed_commod> "
    "   <feed_recipe>natu1</feed_recipe> "
    "   <product_commod>enr_u</product_commod> "
    "   <tails_commod>tails</tails_commod> "
    "   <tails_assay>0.003</tails_assay> "
    "   <initial_feed>243</initial_feed> ";

  int simdur = 1;

  cyclus::MockSim sim(cyclus::AgentSpec
          (":cycamore:Enrichment"), config, simdur);


  sim.AddRecipe("natu1", c_natu1());
  sim.AddRecipe("heu", c_heu());

  sim.AddSink("enr_u")
    .recipe("heu")
    .capacity(10)
    .Finalize();

  int id = sim.Run();

  std::vector<Cond> conds;
  conds.push_back(Cond("Commodity", "==", std::string("enr_u")));
  QueryResult qr = sim.db().Query("Transactions", &conds);
  Material::Ptr m = sim.GetMaterial(qr.GetVal<int>("ResourceId"));

  EXPECT_EQ(1.0, qr.rows.size());
  EXPECT_LE(m->quantity(), 5.0) <<
    "traded quantity exceeds capacity constraint";
}

TEST_F(EnrichmentTest, CheckInitialInventory) {
  // Tests that a request for more material than is available in
  // inventory is partially filled with only the inventory quantity.

  std::string config =
    "   <feed_commod>natu</feed_commod> "
    "   <feed_recipe>natu1</feed_recipe> "
    "   <product_commod>enr_u</product_commod> "
    "   <tails_commod>tails</tails_commod> "
    "   <tails_assay>0.003</tails_assay> "
    "   <initial_tails>500</initial_tails> ";

  int simdur = 1;

  cyclus::MockSim sim(cyclus::AgentSpec
          (":cycamore:Enrichment"), config, simdur);

  sim.AddRecipe("natu1", c_natu1());
  sim.AddRecipe("leu", c_heu());

  sim.AddSource("natu")
    .recipe("natu1")
    .Finalize();
  sim.AddSink("enr_u")
    .recipe("leu")
    .Finalize();
   sim.AddSink("tails")
    .Finalize();

  int id = sim.Run();

  std::vector<Cond> conds;
  conds.push_back(Cond("Time", "==", 0));
  QueryResult qr = sim.db().Query("TimeSeriessupplytails", &conds);
  
  double tails_qty = 500.0;

  EXPECT_EQ(tails_qty, qr.GetVal<double>("Value"));
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
TEST_F(EnrichmentTest, RequestEnrich) {
  // this tests verifies that requests for output material exceeding
  // the maximum allowed enrichment are not fulfilled.

  std::string config =
    "   <feed_commod>natu</feed_commod> "
    "   <feed_recipe>natu1</feed_recipe> "
    "   <product_commod>enr_u</product_commod> "
    "   <tails_commod>tails</tails_commod> "
    "   <tails_assay>0.003</tails_assay> "
    "   <max_enrich>0.19</max_enrich> ";

  int simdur = 2;
  cyclus::MockSim sim(cyclus::AgentSpec
          (":cycamore:Enrichment"), config, simdur);
  sim.AddRecipe("natu1", c_natu1());
  sim.AddRecipe("leu", c_leu());
  sim.AddRecipe("heu", c_heu());

  sim.AddSource("natu")
    .recipe("natu1")
    .Finalize();
  sim.AddSink("enr_u")
    .recipe("leu")
    .capacity(1.0)
    .Finalize();
  sim.AddSink("enr_u")
    .recipe("heu")
    .Finalize();

  int id = sim.Run();

  std::vector<Cond> conds;
  conds.push_back(Cond("Commodity", "==", std::string("enr_u")));
  QueryResult qr = sim.db().Query("Transactions", &conds);
  Material::Ptr m = sim.GetMaterial(qr.GetVal<int>("ResourceId"));

  // Should be only one transaction out of the EF,
  // and it should be 1kg of LEU
  EXPECT_EQ(1.0, qr.rows.size());
  EXPECT_NEAR(1.0, m->quantity(), 0.01) <<
    "Not providing the requested quantity" ;

  CompMap got = m->comp()->mass();
  CompMap want = c_leu()->mass();
  cyclus::compmath::Normalize(&got);
  cyclus::compmath::Normalize(&want);

  CompMap::iterator it;
  for (it = want.begin(); it != want.end(); ++it) {
    EXPECT_DOUBLE_EQ(it->second, got[it->first]) <<
      "nuclide qty off: " << pyne::nucname::name(it->first);
  }
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
TEST_F(EnrichmentTest, TradeTails) {
  // this tests whether tails are being traded.

  std::string config =
    "   <feed_commod>natu</feed_commod> "
    "   <feed_recipe>natu1</feed_recipe> "
    "   <product_commod>enr_u</product_commod> "
    "   <tails_commod>tails</tails_commod> "
    "   <tails_assay>0.003</tails_assay> ";

  // time 1-source to EF, 2-Enrich, add to tails, 3-tails avail. for trade
  int simdur = 3;
  cyclus::MockSim sim(cyclus::AgentSpec
          (":cycamore:Enrichment"), config, simdur);
  sim.AddRecipe("natu1", c_natu1());
  sim.AddRecipe("leu", c_leu());

  sim.AddSource("natu")
    .recipe("natu1")
    .Finalize();
  sim.AddSink("enr_u")
    .recipe("leu")
    .Finalize();
   sim.AddSink("tails")
    .Finalize();

  int id = sim.Run();

  std::vector<Cond> conds;
  conds.push_back(Cond("Commodity", "==", std::string("tails")));
  QueryResult qr = sim.db().Query("Transactions", &conds);

  // Should be exactly one tails transaction
  EXPECT_EQ(1, qr.rows.size());

}
// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
  TEST_F(EnrichmentTest, TailsQty) {
  // this tests whether tails are being traded at correct quantity when
  // requested amount is larger than qty in a single tails-buffer element

  std::string config =
    "   <feed_commod>natu</feed_commod> "
    "   <feed_recipe>natu1</feed_recipe> "
    "   <product_commod>enr_u</product_commod> "
    "   <tails_commod>tails</tails_commod> "
    "   <tails_assay>0.003</tails_assay> ";

  // time 1-source to EF, 2-Enrich, add to tails, 3-tails avail. for trade
  int simdur = 3;
  cyclus::MockSim sim(cyclus::AgentSpec
          (":cycamore:Enrichment"), config, simdur);
  sim.AddRecipe("natu1", c_natu1());
  sim.AddRecipe("leu", c_leu());

  sim.AddSource("natu")
    .recipe("natu1")
    .Finalize();
  sim.AddSink("enr_u")
    .recipe("leu")
    .capacity(0.5)
    .Finalize();
  sim.AddSink("enr_u")
    .recipe("leu")
    .capacity(0.5)
    .Finalize();
  sim.AddSink("tails")
    .Finalize();

  int id = sim.Run();

  std::vector<Cond> conds;
  conds.push_back(Cond("Commodity", "==", std::string("tails")));
  QueryResult qr = sim.db().Query("Transactions", &conds);
  Material::Ptr m = sim.GetMaterial(qr.GetVal<int>("ResourceId"));

  // Should be 2 tails transactions, one from each LEU sink, each 4.125kg.
  // Q * (e_p - e_f)/(e_f - e_t) = 0.5 * (0.04 - 0.007)/(0.007 - 0.003) = 4.125
  EXPECT_EQ(2, qr.rows.size());

  cyclus::SqlStatement::Ptr stmt = sim.db().db().Prepare(
      "SELECT SUM(r.Quantity) FROM Transactions AS t"
      " INNER JOIN Resources AS r ON r.ResourceId = t.ResourceId"
      " WHERE t.Commodity = ?;"
      );

  stmt->BindText(1, "tails");
  stmt->Step();
  EXPECT_NEAR(8.25,stmt->GetDouble(0), 0.01) <<
    "Not providing the requested quantity" ;
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
TEST_F(EnrichmentTest, BidPrefs) {
  // This tests that natu sources are preference-ordered by
  // U235 content

  std::string config =
    "   <feed_commod>natu</feed_commod> "
    "   <feed_recipe>natu1</feed_recipe> "
    "   <product_commod>enr_u</product_commod> "
    "   <tails_commod>tails</tails_commod> "
    "   <tails_assay>0.003</tails_assay> "
    "   <max_feed_inventory>1.0</max_feed_inventory> ";

  int simdur = 1;
  cyclus::MockSim sim(cyclus::AgentSpec
          (":cycamore:Enrichment"), config, simdur);
  sim.AddRecipe("natu1", c_natu1());
  sim.AddRecipe("natu2", c_natu2());

  sim.AddSource("natu")
    .recipe("natu1")
    .capacity(1)
    .Finalize();

  sim.AddSource("natu")
    .recipe("natu2")
    .capacity(1)
    .Finalize();

  int id = sim.Run();

  std::vector<Cond> conds;
  conds.push_back(Cond("Commodity", "==", std::string("natu")));
  QueryResult qr = sim.db().Query("Transactions", &conds);

  // should trade only with #2 since it has higher U235
  EXPECT_EQ(1, qr.rows.size());

  Material::Ptr m = sim.GetMaterial(qr.GetVal<int>("ResourceId"));
  CompMap got = m->comp()->mass();
  CompMap want = c_natu2()->mass();
  cyclus::compmath::Normalize(&got);
  cyclus::compmath::Normalize(&want);

  CompMap::iterator it;
  for (it = want.begin(); it != want.end(); ++it) {
    EXPECT_DOUBLE_EQ(it->second, got[it->first]) <<
      "nuclide qty off: " << pyne::nucname::name(it->first);
  }

}
// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
  TEST_F(EnrichmentTest, NoBidPrefs) {
  // This tests that preference-ordering for sources
  // turns off correctly if flag is used

  std::string config =
    "   <feed_commod>natu</feed_commod> "
    "   <feed_recipe>natu1</feed_recipe> "
    "   <product_commod>enr_u</product_commod> "
    "   <tails_commod>tails</tails_commod> "
    "   <tails_assay>0.003</tails_assay> "
    "   <max_feed_inventory>2.0</max_feed_inventory> "
    "   <order_prefs>0</order_prefs> ";

  int simdur = 1;
  cyclus::MockSim sim(cyclus::AgentSpec
          (":cycamore:Enrichment"), config, simdur);
  sim.AddRecipe("natu1", c_natu1());
  sim.AddRecipe("natu2", c_natu2());

  sim.AddSource("natu")
    .recipe("natu1")
    .capacity(1)
    .Finalize();

  sim.AddSource("natu")
    .recipe("natu2")
    .capacity(1)
    .Finalize();

  int id = sim.Run();

  std::vector<Cond> conds;
  conds.push_back(Cond("Commodity", "==", std::string("natu")));
  QueryResult qr = sim.db().Query("Transactions", &conds);

  // should trade with both to meet its capacity limit
  EXPECT_EQ(2, qr.rows.size());
  }

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
TEST_F(EnrichmentTest, ZeroU235) {
  // Test that offers of natu with no u235 content are rejected

  std::string config =
    "   <feed_commod>natu</feed_commod> "
    "   <feed_recipe>natu1</feed_recipe> "
    "   <product_commod>enr_u</product_commod> "
    "   <tails_commod>tails</tails_commod> "
    "   <tails_assay>0.003</tails_assay> "
    "   <max_feed_inventory>1.0</max_feed_inventory> ";

  int simdur = 1;
  cyclus::MockSim sim(cyclus::AgentSpec
          (":cycamore:Enrichment"), config, simdur);
  sim.AddRecipe("no_u235", c_nou235());
  sim.AddRecipe("natu1", c_natu1());

  sim.AddSource("natu")
    .recipe("no_u235")
    .capacity(1)
    .Finalize();

  int id = sim.Run();

  std::vector<Cond> conds;
  conds.push_back(Cond("Commodity", "==", std::string("natu")));
  // DB table should be empty since there are no transactions
  EXPECT_THROW(sim.db().Query("Transactions", &conds),
         std::exception);
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
void EnrichmentTest::SetUp() {
  cyclus::Env::SetNucDataPath();
  cyclus::Context* ctx = tc_.get();
  src_facility = new Enrichment(ctx);
  trader = tc_.trader();
  InitParameters();
  SetUpSource();
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
void EnrichmentTest::TearDown() {
  delete src_facility;
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
void EnrichmentTest::InitParameters() {
  cyclus::Context* ctx = tc_.get();

  feed_commod = "incommod";
  product_commod = "outcommod";
  tails_commod = "tailscommod";

  feed_recipe = "recipe";
  feed_assay = 0.0072;

  CompMap v;
  v[kU235] = feed_assay;
  v[kU238] = 1 - feed_assay;
  recipe = cyclus::Composition::CreateFromMass(v);
  ctx->AddRecipe(feed_recipe, recipe);

  tails_assay = 0.002;
  swu_capacity = 100;
  max_enrich = 1.0;
  inv_size = 5;

  reserves = 105.5;
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
void EnrichmentTest::SetUpSource() {
  src_facility->feed_recipe = feed_recipe;
  src_facility->feed_commod = feed_commod;
  src_facility->product_commod = product_commod;
  src_facility->tails_commod = tails_commod;
  src_facility->tails_assay = tails_assay;
  src_facility->max_enrich = max_enrich;
  src_facility->SetMaxInventorySize(inv_size);
  src_facility->SwuCapacity(swu_capacity);
  src_facility->initial_feed = reserves;
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
Material::Ptr EnrichmentTest::GetMat(double qty) {
  return Material::CreateUntracked(qty,
                                           tc_.get()->GetRecipe(feed_recipe));
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
void EnrichmentTest::DoAddMat(Material::Ptr mat) {
  src_facility->AddMat_(mat);
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
Material::Ptr EnrichmentTest::DoRequest() {
  return src_facility->Request_();
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
Material::Ptr
EnrichmentTest::DoOffer(Material::Ptr mat) {
  return src_facility->Offer_(mat, mat->quantity());
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
Material::Ptr
EnrichmentTest::DoEnrich(Material::Ptr mat, double qty) {
  auto request_port = boost::make_shared<cyclus::RequestPortfolio<Material>>();
  auto* req = request_port->AddRequest(mat, trader, product_commod);
  cyclus::CommodMap<Material>::type requests;
  requests[product_commod].push_back(req);
  auto ports = src_facility->GetMatlBids(requests);
  if (ports.empty()) {
    throw cyclus::ValueError("no enrichment bid for test request");
  }
  auto* bid = *(*ports.begin())->bids().begin();
  std::vector<cyclus::Trade<Material>> trades(1, {req, bid, qty});
  std::vector<std::pair<cyclus::Trade<Material>, Material::Ptr>> responses;
  src_facility->GetMatlTrades(trades, responses);
  return responses.front().second;
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
TEST_F(EnrichmentTest, Request) {
  // Tests that quantity in material request is accurate
  double req = inv_size;
  double add = 0;
  Material::Ptr mat = DoRequest();
  EXPECT_DOUBLE_EQ(mat->quantity(), req);
  EXPECT_EQ(mat->comp(), tc_.get()->GetRecipe(feed_recipe));

  add = 2 * inv_size / 3;
  req -= add;
  DoAddMat(GetMat(add));
  mat = DoRequest();
  EXPECT_DOUBLE_EQ(mat->quantity(), req);
  EXPECT_EQ(mat->comp(), tc_.get()->GetRecipe(feed_recipe));

  add = inv_size / 3;
  req = 0;
  DoAddMat(GetMat(add));
  mat = DoRequest();
  EXPECT_DOUBLE_EQ(mat->quantity(), req);
  EXPECT_EQ(mat->comp(), tc_.get()->GetRecipe(feed_recipe));
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
TEST_F(EnrichmentTest, ValidReq) {
  // Tests that material requests have U235/(U235+U238) > tails assay
  using cyclus::Composition;

  double qty = 4.5;  // some magic number

  CompMap v1;
  v1[kU235] = 1;
  Material::Ptr mat = Material::CreateUntracked
    (qty,Composition::CreateFromAtom(v1));
  EXPECT_FALSE(src_facility->ValidReq(mat));  // u238 = 0

  CompMap v2;
  v2[kU235] = tails_assay;
  v2[kU238] = 1 - tails_assay;
  mat = Material::CreateUntracked(qty, Composition::CreateFromAtom(v2));
  // u235 / (u235 + u238) <= tails_assay
  EXPECT_FALSE(src_facility->ValidReq(mat));

  CompMap v3;
  v3[kU235] = 1;
  v3[kU238] = 1;
  mat = Material::CreateUntracked(qty, Composition::CreateFromAtom(v3));
  EXPECT_TRUE(src_facility->ValidReq(mat));  // valid
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
  TEST_F(EnrichmentTest, ConstraintConverters) {
    // Tests the SWU and NatU converters to make sure that amount of
    // feed and SWU required are correct to fulfill the enrichment request.
  using cyclus::Composition;

  cyclus::Env::SetNucDataPath();

  double qty = 5;  // 5 kg
  double product_assay = 0.05;  // of 5 w/o enriched U
  CompMap v;
  v[kU235] = product_assay;
  v[kU238] = 1 - product_assay;
  v[kPu239] = 0.5;  // The uranium assay excludes Pu-239.
  Material::Ptr target = Material::CreateUntracked(
      qty, Composition::CreateFromMass(v));

  const double feed_uranium_fraction = 0.8;
  SWUConverter swuc(feed_assay, tails_assay);
  NatUConverter pure_feed(feed_assay, tails_assay, 1.0);
  NatUConverter diluted_feed(feed_assay, tails_assay, feed_uranium_fraction);

  Material::Ptr offer = DoOffer(target);

  EXPECT_NEAR(swuc.convert(target), swuc.convert(offer), 0.001);
  EXPECT_NEAR(pure_feed.convert(offer) / feed_uranium_fraction,
              diluted_feed.convert(offer), 0.001);
  EXPECT_NEAR(diluted_feed.convert(target), diluted_feed.convert(offer), 0.001);
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
TEST_F(EnrichmentTest, Enrich) {
  // Fill a request that consumes exactly one feed lot.
  using cyclus::toolkit::MatQuery;
  using cyclus::Composition;
  using cyclus::toolkit::Assays;
  using cyclus::toolkit::UraniumAssayMass;
  using cyclus::toolkit::SwuRequired;
  using cyclus::toolkit::FeedQty;

  double qty = 5;  // kg
  double product_assay = 0.05;  // of 5 w/o enriched U
  CompMap v;
  v[kU235] = product_assay;
  v[kU238] = 1 - product_assay;
  // target qty need not be = to request qty
  Material::Ptr target = Material::CreateUntracked(
      qty + 10, Composition::CreateFromMass(v));

  Assays assays(feed_assay, UraniumAssayMass(target), tails_assay);
  double swu_req = SwuRequired(qty, assays);
  double natu_req = FeedQty(qty, assays);
  double tails_qty = TailsQty(qty, assays);

  double swu_cap = swu_req * 5;
  src_facility->SwuCapacity(swu_cap);
  src_facility->SetMaxInventorySize(natu_req);
  DoAddMat(GetMat(natu_req));

  Material::Ptr response;
  ASSERT_NO_THROW(response = DoEnrich(target, qty));
  EXPECT_DOUBLE_EQ(src_facility->Tails().quantity(), tails_qty);

  MatQuery q(response);
  EXPECT_EQ(response->quantity(), qty);
  EXPECT_DOUBLE_EQ(product_assay, q.mass_frac(kU235));
  EXPECT_DOUBLE_EQ(1 - product_assay, q.mass_frac(kU238));

  // test too much natu request
  DoAddMat(GetMat(natu_req - 1));
  EXPECT_THROW(response = DoEnrich(target, qty), cyclus::Error);
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
TEST_F(EnrichmentTest, Response) {
  // Exercise fulfillment directly with two feed lots of identical composition
  // and different carried prices. The cheaper lot sits behind the expensive
  // one. Both partial awards use its quote and must draw from that same lot,
  // leaving the expensive lot intact for a later exchange.
  using cyclus::Trade;
  using cyclus::toolkit::Assays;
  using cyclus::toolkit::FeedQty;
  using cyclus::toolkit::SwuRequired;
  using cyclus::toolkit::UraniumAssayMass;

  // problem set up
  std::vector< Trade<Material> > trades;
  std::vector<std::pair<Trade<Material>,
                        Material::Ptr> > responses;

  double qty = 5;  // kg
  double trade_qty = qty / 3;
  double product_assay = 0.05;  // of 5 w/o enriched U

  CompMap v;
  v[kU235] = product_assay;
  v[kU238] = 1 - product_assay;
  // target qty need not be = to request qty
  Material::Ptr target = Material::CreateUntracked(
      qty + 10, cyclus::Composition::CreateFromMass(v));

  Assays assays(feed_assay, UraniumAssayMass(target), tails_assay);
  double swu_req = SwuRequired(qty, assays);
  double natu_req = FeedQty(qty, assays);

  src_facility->SetMaxInventorySize(natu_req * 4);  // not capacitated by nat
  src_facility->SwuCapacity(swu_req);  // swu capacitated

  Material::Ptr front_lot = GetMat(natu_req);
  front_lot->unit_value(5.0);
  DoAddMat(front_lot);
  Material::Ptr selected_lot = GetMat(natu_req);
  DoAddMat(selected_lot);

  auto request_port = boost::make_shared<cyclus::RequestPortfolio<Material>>();
  auto* req = request_port->AddRequest(target, trader, product_commod);
  cyclus::CommodMap<Material>::type requests;
  requests[product_commod].push_back(req);
  auto ports = src_facility->GetMatlBids(requests);
  ASSERT_EQ(1, ports.size());
  const auto& bids = (*ports.begin())->bids();
  ASSERT_EQ(2, bids.size());
  // Select the cheaper quote explicitly to isolate fulfillment from solving.
  auto cheapest = std::min_element(
      bids.begin(), bids.end(), [](const auto* a, const auto* b) {
        return a->unit_cost() < b->unit_cost();
      });
  trades.assign(2, Trade<Material>(req, *cheapest, trade_qty));

  ASSERT_NO_THROW(src_facility->GetMatlTrades(trades, responses));
  ASSERT_EQ(2, responses.size());
  EXPECT_DOUBLE_EQ(natu_req, front_lot->quantity());
  EXPECT_NEAR(natu_req - FeedQty(2 * trade_qty, assays),
              selected_lot->quantity(), cyclus::eps());
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
TEST_F(EnrichmentTest, CostFlow) {
  // Follow one purchased lot through three exchanges. Buy diluted feed in
  // the first, use it to partially fill a product order in the second, and
  // sell the resulting tails in the third. Check that the product price
  // recovers the supplier's price for all the feed consumed plus the SWU
  // charge, that the feed request modifier affects only the inbound arc,
  // and that the cost allocation leaves tails at zero.
  const double feed_assay = 0.007;
  const double product_assay = 0.04;
  const double tails_assay = 0.003;
  const double feed_uranium_fraction = 0.5;
  const double feed_quantity = 20.0;
  const double unit_cost = 3.0;
  const double unit_cost_mod = 0.25;
  const double requested_product_quantity = 5.0;

  std::stringstream config;
  config << "<feed_commod>feed</feed_commod>"
         << "<feed_recipe>diluted_feed</feed_recipe>"
         << "<product_commod>product</product_commod>"
         << "<tails_commod>tails</tails_commod>"
         << "<tails_assay>" << tails_assay << "</tails_assay>"
         << "<max_feed_inventory>" << feed_quantity << "</max_feed_inventory>"
         << "<unit_cost>" << unit_cost << "</unit_cost>"
         << "<unit_cost_mod>" << unit_cost_mod << "</unit_cost_mod>";
  cyclus::MockSim sim(cyclus::AgentSpec(":cycamore:Enrichment"), config.str(), 3);
  // Dilution makes the mass paid for differ from the uranium mass consumed.
  CompMap feed;
  feed[kU235] = feed_assay * feed_uranium_fraction;
  feed[kU238] = (1.0 - feed_assay) * feed_uranium_fraction;
  feed[kO16] = 1.0 - feed_uranium_fraction;
  sim.AddRecipe("diluted_feed", cyclus::Composition::CreateFromMass(feed));
  sim.AddRecipe("leu", c_leu());
  sim.AddSource("feed")
      .recipe("diluted_feed")
      .capacity(feed_quantity)
      .lifetime(1)
      .Finalize();
  sim.AddSink("product")
      .recipe("leu")
      .capacity(requested_product_quantity)
      .start(1)
      .lifetime(1)
      .Finalize();
  sim.AddSink("tails").start(2).Finalize();

  sim.Run();

  std::vector<Cond> conds(1, Cond("Commodity", "==", std::string("feed")));
  QueryResult incoming = sim.db().Query("Transactions", &conds);
  ASSERT_EQ(1, incoming.rows.size());
  double feed_unit_value = incoming.GetVal<double>("UnitCost");
  EXPECT_DOUBLE_EQ(cyclus::kDefaultUnitCost, feed_unit_value);
  Material::Ptr purchased = sim.GetMaterial(incoming.GetVal<int>("ResourceId"));
  EXPECT_DOUBLE_EQ(feed_quantity, purchased->quantity());
  // This lot matches the reference feed, so its valuation credit is zero.
  EXPECT_DOUBLE_EQ(unit_cost_mod, incoming.GetVal<double>("UnitCostMod"));
  EXPECT_NEAR(feed_unit_value + unit_cost_mod,
              incoming.GetVal<double>("ArcCost"), cyclus::eps());

  cyclus::toolkit::Assays assays(feed_assay, product_assay, tails_assay);
  // Convert uranium-only feed requirements to total purchased material mass.
  double feed_per_kg =
      cyclus::toolkit::FeedQty(1.0, assays) / feed_uranium_fraction;
  double swu_per_kg = cyclus::toolkit::SwuRequired(1.0, assays);
  double expected_unit_cost =
      feed_per_kg * feed_unit_value + swu_per_kg * unit_cost;

  conds[0] = Cond("Commodity", "==", std::string("product"));
  QueryResult product = sim.db().Query("Transactions", &conds);
  ASSERT_EQ(1, product.rows.size());
  Material::Ptr delivered = sim.GetMaterial(product.GetVal<int>("ResourceId"));
  // The available feed limits the fill, and the quote is per kg delivered.
  EXPECT_NEAR(feed_quantity / feed_per_kg, delivered->quantity(), cyclus::eps());
  EXPECT_NEAR(expected_unit_cost, product.GetVal<double>("UnitCost"),
              cyclus::eps());
  EXPECT_NEAR(expected_unit_cost, product.GetVal<double>("ArcCost"),
              cyclus::eps());

  // Recorded feed and SWU reflect the award rather than the original request.
  QueryResult work = sim.db().Query("Enrichments", NULL);
  ASSERT_EQ(1, work.rows.size());
  EXPECT_NEAR(feed_quantity, work.GetVal<double>("Natural_Uranium"),
              cyclus::eps());
  EXPECT_NEAR(delivered->quantity() * swu_per_kg, work.GetVal<double>("SWU"),
              cyclus::eps());

  conds[0] = Cond("Commodity", "==", std::string("tails"));
  QueryResult tails = sim.db().Query("Transactions", &conds);
  ASSERT_EQ(1, tails.rows.size());
  EXPECT_DOUBLE_EQ(0.0, tails.GetVal<double>("UnitCost"));
  EXPECT_DOUBLE_EQ(0.0, tails.GetVal<double>("ArcCost"));
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
TEST_F(EnrichmentTest, FeedBreakEvenCredit) {
  // Compare a reference offer with two offers of the same richer feed.
  // Both richer offers command a premium over the reference price. One
  // premium is small enough to recover through lower feed and SWU use,
  // while the other exceeds those savings. The arc costs should reflect
  // that difference and preserve the supplier prices and request modifier.
  using cyclus::toolkit::Assays;
  using cyclus::toolkit::FeedQty;
  using cyclus::toolkit::SwuRequired;

  const double benchmark_product_assay = 0.04;
  const double richer_feed_assay = 0.01;
  const double benchmark_price = cyclus::kDefaultUnitCost;
  const double operating_cost = cyclus::kDefaultUnitCost;
  const double request_mod = 0.25;
  const double price_step = 0.1;

  Assays benchmark(feed_assay, benchmark_product_assay, tails_assay);
  Assays richer(richer_feed_assay, benchmark_product_assay, tails_assay);
  double benchmark_cost = FeedQty(1.0, benchmark) * benchmark_price +
                          SwuRequired(1.0, benchmark) * operating_cost;
  // Solve for the price that makes one kg of reference product cost the same.
  double break_even =
      (benchmark_cost - SwuRequired(1.0, richer) * operating_cost) /
      FeedQty(1.0, richer);
  ASSERT_GT(break_even - price_step, benchmark_price);

  auto request_port = boost::make_shared<cyclus::RequestPortfolio<Material>>();
  auto* req = request_port->AddRequest(GetMat(1.0), src_facility, feed_commod,
                                       request_mod);
  auto bid_port = boost::make_shared<cyclus::BidPortfolio<Material>>();
  auto* reference = bid_port->AddBid(req, GetMat(1.0), trader, false,
                                     benchmark_price);
  auto* better_deal = bid_port->AddBid(
      req, Material::CreateUntracked(1.0, c_natu2()), trader, false,
      break_even - price_step);
  auto* worse_deal = bid_port->AddBid(
      req, Material::CreateUntracked(1.0, c_natu2()), trader, false,
      break_even + price_step);

  // Seed the arc costs the way the DRE does before invoking the adjustment.
  cyclus::RequestBidMap<Material>::type arcs;
  for (auto* bid : {reference, better_deal, worse_deal}) {
    arcs[req][bid] = bid->unit_cost() + req->unit_cost_mod();
  }
  src_facility->AdjustMatlParams(arcs);

  double reference_arc = benchmark_price + request_mod;
  EXPECT_NEAR(reference_arc, arcs.at(req).at(reference), cyclus::eps());
  EXPECT_NEAR(reference_arc - price_step, arcs.at(req).at(better_deal),
              cyclus::eps());
  EXPECT_NEAR(reference_arc + price_step, arcs.at(req).at(worse_deal),
              cyclus::eps());
  // Arc ranking preserves the underlying purchase prices and modifier.
  EXPECT_DOUBLE_EQ(break_even - price_step, better_deal->unit_cost());
  EXPECT_DOUBLE_EQ(break_even + price_step, worse_deal->unit_cost());
  EXPECT_DOUBLE_EQ(request_mod, req->unit_cost_mod());
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
TEST_F(EnrichmentTest, ExhaustedLotGreedy) {
  // Exercise the greedy solver with two buyers competing for the same two
  // lots. The cheaper lot can cover only part of the first buyer's order,
  // so that order also draws from the second lot. The second buyer can then
  // receive only the remaining output from the second lot. This exercises
  // the second lot's shared capacity after the cheaper lot is exhausted.
  using cyclus::toolkit::Assays;
  using cyclus::toolkit::FeedQty;
  using cyclus::toolkit::SwuRequired;

  const double first_feed_assay = 0.007;
  const double second_feed_assay = 0.01;
  const double product_assay = 0.04;
  const double tails_assay = 0.003;
  const double first_lot_mass = 10.0;
  const double second_lot_mass = 12.0;
  const double operating_cost = 0.1;
  const double demand_per_sink = 2.0;
  const int exchange_time = 1;

  std::stringstream config;
  config << "<feed_commod>feed</feed_commod>"
         << "<feed_recipe>first_lot</feed_recipe>"
         << "<product_commod>product</product_commod>"
         << "<tails_commod>tails</tails_commod>"
         << "<tails_assay>" << tails_assay << "</tails_assay>"
         << "<initial_feed>" << first_lot_mass << "</initial_feed>"
         << "<max_feed_inventory>" << first_lot_mass + second_lot_mass
         << "</max_feed_inventory>"
         << "<unit_cost>" << operating_cost << "</unit_cost>";
  cyclus::MockSim sim(cyclus::AgentSpec(":cycamore:Enrichment"), config.str(), 2);
  sim.AddRecipe("first_lot", c_natu1());
  sim.AddRecipe("second_lot", c_natu2());
  sim.AddRecipe("leu", c_leu());
  sim.AddSource("feed")
      .recipe("second_lot")
      .capacity(second_lot_mass)
      .lifetime(1)
      .Finalize();
  // Start both buyers after the second lot arrives so they share one solve.
  for (int i = 0; i < 2; ++i) {
    sim.AddSink("product").recipe("leu").capacity(demand_per_sink)
        .start(exchange_time).Finalize();
  }
  ASSERT_NO_THROW(sim.Run());

  Assays first(first_feed_assay, product_assay, tails_assay);
  Assays second(second_feed_assay, product_assay, tails_assay);
  // The initial lot carries zero feed cost, making its product quote cheaper.
  double first_price = SwuRequired(1.0, first) * operating_cost;
  double second_price = SwuRequired(1.0, second) * operating_cost +
                        FeedQty(1.0, second) * cyclus::kDefaultUnitCost;
  ASSERT_LT(first_price, second_price);
  double first_capacity = first_lot_mass / FeedQty(1.0, first);
  double second_capacity = second_lot_mass / FeedQty(1.0, second);
  // The first buyer must use both lots, and the second must be partially filled.
  ASSERT_LT(first_capacity, demand_per_sink);
  ASSERT_GT(first_capacity + second_capacity, demand_per_sink);
  ASSERT_LT(first_capacity + second_capacity, 2 * demand_per_sink);

  std::vector<Cond> conds(1, Cond("Commodity", "==", std::string("product")));
  QueryResult product = sim.db().Query("Transactions", &conds);
  // The recorded bid price identifies which lot backed each delivery.
  double first_product = 0.0;
  double second_product = 0.0;
  std::map<int, double> delivered;
  for (std::size_t i = 0; i < product.rows.size(); ++i) {
    EXPECT_EQ(exchange_time, product.GetVal<int>("Time", i));
    double unit_cost = product.GetVal<double>("UnitCost", i);
    double qty = sim.GetMaterial(product.GetVal<int>("ResourceId", i))->quantity();
    delivered[product.GetVal<int>("ReceiverId", i)] += qty;
    if (cyclus::AlmostEq(unit_cost, first_price)) {
      first_product += qty;
    } else {
      EXPECT_NEAR(second_price, unit_cost, cyclus::eps());
      second_product += qty;
    }
  }
  EXPECT_EQ(2, delivered.size());
  for (const auto& sink : delivered) {
    EXPECT_LE(sink.second, demand_per_sink + cyclus::eps());
  }
  EXPECT_NEAR(first_capacity, first_product, cyclus::eps());
  EXPECT_NEAR(second_capacity, second_product, cyclus::eps());

  // Check aggregate material and work against the lots used in the exchange.
  QueryResult work = sim.db().Query("Enrichments", NULL);
  double used_feed = 0.0;
  double used_swu = 0.0;
  for (std::size_t i = 0; i < work.rows.size(); ++i) {
    used_feed += work.GetVal<double>("Natural_Uranium", i);
    used_swu += work.GetVal<double>("SWU", i);
  }
  EXPECT_NEAR(first_lot_mass + second_lot_mass, used_feed, cyclus::eps());
  EXPECT_NEAR(SwuRequired(first_product, first) +
                  SwuRequired(second_product, second),
              used_swu, cyclus::eps());
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
TEST_F(EnrichmentTest, PositionInitialize) {
  // this tests verifies the initialization of the latitude variable

  std::string config =
    "   <feed_commod>natu</feed_commod> "
    "   <feed_recipe>natu1</feed_recipe> "
    "   <product_commod>enr_u</product_commod> "
    "   <tails_commod>tails</tails_commod> "
    "   <max_feed_inventory>1.0</max_feed_inventory> "
    "   <tails_assay>0.003</tails_assay> ";

  int simdur = 1;
  cyclus::MockSim sim(cyclus::AgentSpec
          (":cycamore:Enrichment"), config, simdur);
  sim.AddRecipe("natu1", c_natu1());

  sim.AddSource("natu")
    .recipe("natu1")
    .Finalize();

  int id = sim.Run();

  QueryResult qr = sim.db().Query("AgentPosition", NULL);
  EXPECT_EQ(qr.GetVal<double>("Latitude"), 0.0);
  EXPECT_EQ(qr.GetVal<double>("Longitude"), 0.0);
}

TEST_F(EnrichmentTest, PositionInitialize2) {
  // this tests verifies the initialization of the longitude
  // variable

  std::string config =
    "   <feed_commod>natu</feed_commod> "
    "   <feed_recipe>natu1</feed_recipe> "
    "   <product_commod>enr_u</product_commod> "
    "   <tails_commod>tails</tails_commod> "
    "   <max_feed_inventory>1.0</max_feed_inventory> "
    "   <tails_assay>0.003</tails_assay> "
    "   <latitude>50.0</latitude> "
    "   <longitude>35.0</longitude> ";

  int simdur = 1;
  cyclus::MockSim sim(cyclus::AgentSpec
          (":cycamore:Enrichment"), config, simdur);
  sim.AddRecipe("natu1", c_natu1());

  sim.AddSource("natu")
    .recipe("natu1")
    .Finalize();

  int id = sim.Run();

  QueryResult qr = sim.db().Query("AgentPosition", NULL);
  EXPECT_EQ(qr.GetVal<double>("Latitude"), 50.0);
  EXPECT_EQ(qr.GetVal<double>("Longitude"), 35.0);
}


}  // namespace cycamore

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
cyclus::Agent* EnrichmentConstructor(cyclus::Context* ctx) {
  return new cycamore::Enrichment(ctx);
}

// required to get functionality in cyclus agent unit tests library
#ifndef CYCLUS_AGENT_TESTS_CONNECTED
int ConnectAgentTests();
static int cyclus_agent_tests_connected = ConnectAgentTests();
#define CYCLUS_AGENT_TESTS_CONNECTED cyclus_agent_tests_connected
#endif  // CYCLUS_AGENT_TESTS_CONNECTED

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
INSTANTIATE_TEST_SUITE_P(EnrichmentFac, FacilityTests,
                        Values(&EnrichmentConstructor));
INSTANTIATE_TEST_SUITE_P(EnrichmentFac, AgentTests,
                        Values(&EnrichmentConstructor));
