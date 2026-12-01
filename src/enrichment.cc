// Implements the Enrichment class
#include "enrichment.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <sstream>
#include <vector>

#include <boost/lexical_cast.hpp>

using cyclus::Material;

namespace cycamore {

namespace enrichment_detail {
constexpr cyclus::Nuc kU235 = 922350000;
constexpr cyclus::Nuc kU238 = 922380000;
constexpr double kDefaultReferenceProductAssay = 0.04;

struct FeedComposition {
  explicit FeedComposition(Material::Ptr material)
      : assay(cyclus::toolkit::UraniumAssayMass(material)),
        uranium_fraction(cyclus::toolkit::UraniumQty(material) /
                         material->quantity()) {}

  bool Usable(double tails_assay) const {
    return uranium_fraction > 0.0 && assay > tails_assay && assay < 1.0;
  }

  double assay;
  double uranium_fraction;
};

struct Requirements {
  double feed;
  double swu;
};

Requirements RequirementsPerKg(const FeedComposition& feed,
                               double product_assay, double tails_assay) {
  double feed_assay = std::min(feed.assay, product_assay);
  cyclus::toolkit::Assays assays(feed_assay, product_assay, tails_assay);
  return {cyclus::toolkit::FeedQty(1.0, assays) / feed.uranium_fraction,
          cyclus::toolkit::SwuRequired(1.0, assays)};
}

// A capacity constraint consumes only the amounts associated with its offers.
class OfferRequirements : public cyclus::Converter<Material> {
 public:
  void Add(Material::Ptr offer, double per_kg) {
    requirements_[offer] = per_kg * offer->quantity();
  }

  double convert(
      Material::Ptr offer, const cyclus::Arc*,
      const cyclus::ExchangeTranslationContext<Material>*) const override {
    auto it = requirements_.find(offer);
    return it == requirements_.end() ? 0.0 : it->second;
  }

 private:
  std::map<Material::Ptr, double> requirements_;
};
}  // namespace enrichment_detail

using enrichment_detail::FeedComposition;
using enrichment_detail::kDefaultReferenceProductAssay;
using enrichment_detail::kU235;
using enrichment_detail::kU238;
using enrichment_detail::OfferRequirements;
using enrichment_detail::Requirements;
using enrichment_detail::RequirementsPerKg;

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
Enrichment::Enrichment(cyclus::Context* ctx)
    : cyclus::Facility(ctx),
      tails_assay(0),
      swu_capacity(0),
      max_enrich(1),
      initial_feed(0),
      feed_commod(""),
      feed_recipe(""),
      product_commod(""),
      tails_commod(""),
      unit_cost(cyclus::kDefaultUnitCost),
      unit_cost_mod(cyclus::kDefaultUnitCostMod),
      order_prefs(true),
      reference_product_assay(kDefaultReferenceProductAssay),
      reference_feed_cost(cyclus::kDefaultUnitCost) {}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
Enrichment::~Enrichment() {}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
std::string Enrichment::str() {
  std::stringstream ss;
  ss << cyclus::Facility::str() << " with enrichment facility parameters:"
     << " * SWU capacity: " << SwuCapacity()
     << " * Tails assay: " << tails_assay << " * Feed lots: " << inventory.count()
     << " * Unit cost per SWU: " << unit_cost
     << " * Input cyclus::Commodity: " << feed_commod
     << " * Output cyclus::Commodity: " << product_commod
     << " * Tails cyclus::Commodity: " << tails_commod;
  return ss.str();
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
void Enrichment::Build(cyclus::Agent* parent) {
  Facility::Build(parent);

  if (initial_feed > 0) {
    inventory.Push(Material::Create(this, initial_feed,
                                    context()->GetRecipe(feed_recipe)));
    }
  if (initial_tails > 0) {
      cyclus::CompMap comp;
      comp[kU235] = tails_assay;
      comp[kU238] = 1 - tails_assay;
      tails.Push(Material::Create(this, initial_tails, cyclus::Composition::CreateFromAtom(comp)));
    }

  LOG(cyclus::LEV_DEBUG2, "EnrFac") << "Enrichment "
                                    << " entering the simuluation: ";
  LOG(cyclus::LEV_DEBUG2, "EnrFac") << str();
}

void Enrichment::EnterNotify() {
  cyclus::Facility::EnterNotify();
  InitializePosition();
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
void Enrichment::Tick() {
  current_swu_capacity = SwuCapacity();

}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
void Enrichment::Tock() {
  using cyclus::toolkit::RecordTimeSeries;
  LOG(cyclus::LEV_INFO4, "EnrFac") << prototype() << " used "
                                   << intra_timestep_swu_ << " SWU";
  RecordTimeSeries<cyclus::toolkit::ENRICH_SWU>(this, intra_timestep_swu_);
  LOG(cyclus::LEV_INFO4, "EnrFac") << prototype() << " used "
                                   << intra_timestep_feed_ << " feed";
  RecordTimeSeries<cyclus::toolkit::ENRICH_FEED>(this, intra_timestep_feed_);
  RecordTimeSeries<double>("demand"+feed_commod, this, intra_timestep_feed_);
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
std::set<cyclus::RequestPortfolio<Material>::Ptr>
Enrichment::GetMatlRequests() {
  using cyclus::RequestPortfolio;

  std::set<RequestPortfolio<Material>::Ptr> ports;
  RequestPortfolio<Material>::Ptr port(new RequestPortfolio<Material>());
  Material::Ptr mat = Request_();
  double amt = mat->quantity();

  if (amt > cyclus::eps_rsrc()) {
    port->AddRequest(mat, this, feed_commod, unit_cost_mod);
    ports.insert(port);
  }

  return ports;
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
// Compare feed offers by the cost of making the same reference product.
// Credit each offer for how much more per kg the facility can pay for it
// before production costs reach the benchmark.
void Enrichment::AdjustMatlParams(
    cyclus::RequestBidMap<Material>::type& rb_map) {
  if (!order_prefs || rb_map.empty()) {
    return;
  }

  // Keep the benchmark within the facility's permitted product range.
  const double product_assay = std::min(reference_product_assay, max_enrich);
  if (!std::isfinite(reference_product_assay) ||
      reference_product_assay <= tails_assay || reference_product_assay >= 1.0 ||
      !std::isfinite(reference_feed_cost) || reference_feed_cost < 0.0) {
    throw cyclus::ValueError(Agent::InformErrorMsg(
        "requires a finite, nonnegative reference feed cost and a reference "
        "product assay above the tails assay and below one."));
  }
  // Price one kg of benchmark product using the configured feed recipe.
  const FeedComposition reference_feed(
      Material::CreateUntracked(1.0, context()->GetRecipe(feed_recipe)));
  const bool has_benchmark = reference_feed.Usable(tails_assay) &&
                             product_assay > tails_assay && tails_assay > 0.0;
  double benchmark_cost = 0.0;
  if (has_benchmark) {
    Requirements reference =
        RequirementsPerKg(reference_feed, product_assay, tails_assay);
    benchmark_cost =
        reference.feed * reference_feed_cost + reference.swu * unit_cost;
  }

  for (auto& request : rb_map) {
    auto& bids = request.second;
    for (auto bid = bids.begin(); bid != bids.end();) {
      Material::Ptr offer = bid->first->offer();
      if (offer->quantity() <= 0.0) {
        bid = bids.erase(bid);
        continue;
      }
      FeedComposition feed(offer);
      // Erasing the entry removes unusable feed from the exchange graph.
      if (!feed.Usable(tails_assay)) {
        bid = bids.erase(bid);
        continue;
      }
      if (has_benchmark) {
        Requirements offered = RequirementsPerKg(feed, product_assay, tails_assay);
        // The benchmark budget left after SWU charges can pay for feed.
        double break_even =
            (benchmark_cost - offered.swu * unit_cost) / offered.feed;
        // The credit changes ArcCost while the supplier's UnitCost carries through.
        bid->second -= break_even - reference_feed_cost;
      }
      ++bid;
    }
  }
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
void Enrichment::AcceptMatlTrades(
    const std::vector<std::pair<cyclus::Trade<Material>,
                                Material::Ptr> >& responses) {
  // see
  // http://stackoverflow.com/questions/5181183/boostshared-ptr-and-inheritance
  std::vector<std::pair<cyclus::Trade<Material>,
                        Material::Ptr> >::const_iterator it;
  for (it = responses.begin(); it != responses.end(); ++it) {
    AddMat_(it->second);
  }
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
// Quote each product request against each eligible feed lot using the lot's
// carried feed cost plus its SWU charge per kg of product. Lot capacities
// prevent double-booking feed, and all product bids share one SWU limit.
// Offer existing tails at zero cost from a separate portfolio.
std::set<cyclus::BidPortfolio<Material>::Ptr> Enrichment::GetMatlBids(
    cyclus::CommodMap<Material>::type& out_requests) {
  using cyclus::BidPortfolio;
  using cyclus::CapacityConstraint;
  using cyclus::Request;
  using cyclus::toolkit::MatVec;
  using cyclus::toolkit::RecordTimeSeries;

  std::set<BidPortfolio<Material>::Ptr> ports;
  product_bids_.clear();

  RecordTimeSeries<double>("supply" + tails_commod, this, tails.quantity());
  RecordTimeSeries<double>("supply" + product_commod, this, inventory.quantity());
  if ((out_requests.count(tails_commod) > 0) && (tails.quantity() > 0)) {
    BidPortfolio<Material>::Ptr tails_port(new BidPortfolio<Material>());

    std::vector<Request<Material>*>& tails_requests =
        out_requests[tails_commod];
    std::vector<Request<Material>*>::iterator it;
    for (it = tails_requests.begin(); it != tails_requests.end(); ++it) {
      // offer bids for all tails material, keeping discrete quantities
      // to preserve possible variation in composition
      MatVec mats = tails.PopN(tails.count());
      tails.Push(mats);
      for (int k = 0; k < mats.size(); k++) {
        Material::Ptr m = mats[k];
        Request<Material>* req = *it;
        tails_port->AddBid(req, m, this, false, 0.0);
      }
    }
    // overbidding (bidding on every offer)
    // add an overall capacity constraint
    CapacityConstraint<Material> tails_constraint(tails.quantity());
    tails_port->AddConstraint(tails_constraint);
    LOG(cyclus::LEV_INFO5, "EnrFac") << prototype()
                                     << " adding tails capacity constraint of "
                                     << tails.capacity();
    ports.insert(tails_port);
  }

  if (out_requests.count(product_commod) > 0 && !inventory.empty() &&
      current_swu_capacity > 0.0 && tails_assay > 0.0) {
    BidPortfolio<Material>::Ptr product_port(new BidPortfolio<Material>());
    boost::shared_ptr<OfferRequirements> swu_limit(new OfferRequirements());

    // ResBuf exposes lots through PopN. Restore the separate lots immediately
    // in their original order, without taking any material from them.
    MatVec lots = inventory.PopN(inventory.count());
    inventory.Push(lots);
    for (const Material::Ptr& lot : lots) {
      if (lot->quantity() <= cyclus::eps_rsrc()) {
        continue;
      }
      FeedComposition feed(lot);
      if (!feed.Usable(tails_assay)) {
        continue;
      }
      boost::shared_ptr<OfferRequirements> lot_limit(new OfferRequirements());
      bool has_offers = false;
      for (Request<Material>* req : out_requests.at(product_commod)) {
        Material::Ptr target = req->target();
        double assay = cyclus::toolkit::UraniumAssayMass(target);
        if (target->quantity() <= cyclus::eps_rsrc() || assay < feed.assay ||
            (assay > max_enrich && !cyclus::AlmostEq(assay, max_enrich)) ||
            !ValidReq(target)) {
          continue;
        }

        Requirements needs = RequirementsPerKg(feed, assay, tails_assay);
        double qty = std::min(target->quantity(), lot->quantity() / needs.feed);
        if (qty <= cyclus::eps_rsrc()) {
          continue;
        }
        Material::Ptr offer = Offer_(target, qty);
        double bid_cost = needs.feed * lot->unit_value() + needs.swu * unit_cost;
        product_port->AddBid(req, offer, this, false, bid_cost);
        lot_limit->Add(offer, needs.feed);
        swu_limit->Add(offer, needs.swu);
        product_bids_.emplace(offer, ProductBid{lot, needs.feed, needs.swu});
        has_offers = true;
      }
      if (has_offers) {
        product_port->AddConstraint(CapacityConstraint<Material>(
            lot->quantity(), lot_limit));
      }
    }
    if (!product_bids_.empty()) {
      product_port->AddConstraint(CapacityConstraint<Material>(
          current_swu_capacity, swu_limit));
      ports.insert(product_port);
    }
  }
  return ports;
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
bool Enrichment::ValidReq(const Material::Ptr mat) {
  cyclus::toolkit::MatQuery q(mat);
  double u235 = q.atom_frac(kU235);
  double u238 = q.atom_frac(kU238);
  return (u238 > 0 && u235 / (u235 + u238) > tails_assay);
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
void Enrichment::GetMatlTrades(
    const std::vector<cyclus::Trade<Material> >& trades,
    std::vector<std::pair<cyclus::Trade<Material>,
                          Material::Ptr> >& responses) {
  intra_timestep_swu_ = 0;
  intra_timestep_feed_ = 0;

  // Check all awards before changing inventory. Several of them can use one lot.
  std::map<Material::Ptr, double> feed_used;
  double swu_used = 0.0;
  for (const auto& trade : trades) {
    if (trade.request->commodity() == tails_commod) {
      continue;
    }
    auto bid = product_bids_.find(trade.bid->offer());
    if (bid == product_bids_.end()) {
      throw cyclus::ValueError(Agent::InformErrorMsg(
          "received a product award without an associated feed lot."));
    }
    const ProductBid& quote = bid->second;
    double& used = feed_used[quote.feed];
    used += trade.amt * quote.feed_per_kg;
    if (used > quote.feed->quantity() + cyclus::eps_rsrc()) {
      throw cyclus::ValueError(Agent::InformErrorMsg(
          "is being asked to consume more feed than is available in a lot."));
    }
    swu_used += trade.amt * quote.swu_per_kg;
  }
  if (cyclus::IsNegative(current_swu_capacity - swu_used)) {
    throw cyclus::ValueError(Agent::InformErrorMsg(
        "is being asked to provide more than its SWU capacity."));
  }

  // Extracting directly from a lot would bypass ResBuf's quantity accounting.
  cyclus::toolkit::MatVec lots;
  if (!feed_used.empty()) {
    lots = inventory.PopN(inventory.count());
  }
  auto restore_feed = [&]() {
    lots.erase(std::remove_if(lots.begin(), lots.end(),
                              [](const Material::Ptr& lot) {
                                return lot->quantity() <= 0.0;
                              }),
               lots.end());
    inventory.Push(lots);
    product_bids_.clear();
  };

  try {
    for (const auto& trade : trades) {
      Material::Ptr response;
      if (trade.request->commodity() == tails_commod) {
        double qty = std::min(trade.amt, tails.quantity());
        response = tails.Pop(qty, cyclus::eps_rsrc());
      } else {
        Material::Ptr offer = trade.bid->offer();
        response = Enrich_(offer, trade.amt, product_bids_.at(offer));
      }
      responses.push_back(std::make_pair(trade, response));
    }
  } catch (...) {
    restore_feed();
    throw;
  }
  restore_feed();
}
// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
void Enrichment::AddMat_(Material::Ptr mat) {
  // Elements and isotopes other than U-235, U-238 are sent directly to tails
  cyclus::CompMap cm = mat->comp()->atom();
  bool extra_u = false;
  bool other_elem = false;
  for (cyclus::CompMap::const_iterator it = cm.begin(); it != cm.end(); ++it) {
    if (pyne::nucname::znum(it->first) == 92) {
      if (pyne::nucname::anum(it->first) != 235 &&
          pyne::nucname::anum(it->first) != 238 && it->second > 0) {
        extra_u = true;
      }
    } else if (it->second > 0) {
      other_elem = true;
    }
  }
  if (extra_u) {
    cyclus::Warn<cyclus::VALUE_WARNING>(
        "More than 2 isotopes of U.  "
        "Istopes other than U-235, U-238 are sent directly to tails.");
  }
  if (other_elem) {
    cyclus::Warn<cyclus::VALUE_WARNING>(
        "Non-uranium elements are "
        "sent directly to tails.");
  }

  LOG(cyclus::LEV_INFO5, "EnrFac") << prototype() << " is initially holding "
                                   << inventory.quantity() << " total.";

  try {
    inventory.Push(mat);
  } catch (cyclus::Error& e) {
    e.msg(Agent::InformErrorMsg(e.msg()));
    throw e;
  }

  LOG(cyclus::LEV_INFO5, "EnrFac")
      << prototype() << " added " << mat->quantity() << " of " << feed_commod
      << " to its inventory, which is holding " << inventory.quantity()
      << " total.";
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
Material::Ptr Enrichment::Request_() {
  double qty = std::max(0.0, inventory.capacity() - inventory.quantity());
  return Material::CreateUntracked(qty,
                                           context()->GetRecipe(feed_recipe));
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
Material::Ptr Enrichment::Offer_(Material::Ptr mat, double qty) {
  cyclus::toolkit::MatQuery q(mat);
  cyclus::CompMap comp;
  comp[kU235] = q.atom_frac(kU235);
  comp[kU238] = q.atom_frac(kU238);
  return Material::CreateUntracked(
      qty, cyclus::Composition::CreateFromAtom(comp));
}
// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
Material::Ptr Enrichment::Enrich_(Material::Ptr mat, double qty,
                                   const ProductBid& bid) {
  double feed_req = std::min(qty * bid.feed_per_kg, bid.feed->quantity());
  double swu_req = qty * bid.swu_per_kg;
  Material::Ptr consumed = bid.feed->ExtractQty(feed_req);
  Material::Ptr response = consumed->ExtractComp(qty, mat->comp());
  // Product pricing includes the full value of the feed and SWU.
  if (consumed->quantity() > 0.0) {
    consumed->unit_value(0.0);
    tails.Push(consumed);
  }

  current_swu_capacity -= swu_req;
  intra_timestep_swu_ += swu_req;
  intra_timestep_feed_ += feed_req;
  RecordEnrichment_(feed_req, swu_req);

  LOG(cyclus::LEV_INFO5, "EnrFac") << prototype() << " enriched " << qty
                                   << " kg using " << feed_req << " kg of feed"
                                   << " and " << swu_req << " SWU.";
  return response;
}

// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
void Enrichment::RecordEnrichment_(double natural_u, double swu) {
  using cyclus::Context;
  using cyclus::Agent;

  LOG(cyclus::LEV_DEBUG1, "EnrFac") << prototype()
                                    << " has enriched a material:";
  LOG(cyclus::LEV_DEBUG1, "EnrFac") << "  * Amount: " << natural_u;
  LOG(cyclus::LEV_DEBUG1, "EnrFac") << "  *    SWU: " << swu;

  Context* ctx = Agent::context();
  ctx->NewDatum("Enrichments")
      ->AddVal("AgentId", id())
      ->AddVal("Time", ctx->time())
      ->AddVal("Natural_Uranium", natural_u)
      ->AddVal("SWU", swu)
      ->Record();
}
// - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
extern "C" cyclus::Agent* ConstructEnrichment(cyclus::Context* ctx) {
  return new Enrichment(ctx);
}

}  // namespace cycamore
