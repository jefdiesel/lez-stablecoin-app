#include "private_world.h"

LOGOS_TEST(opensAndClosesWithEverythingBackInPrivate)
{
    World world;
    world.add("savings", true, "1000", "500", {});
    LOGOS_ASSERT_EQ(joined(world.run(ask("open", "300", "100"))), joined(Names { "fund", "keep", "supply", "open", "purse", "mint" }));
    LOGOS_ASSERT_EQ(word(world.all["coins"], "stablecoin"), std::string("100"));
    // The fee is paid from other stablecoins.
    world.add("bought", true, "0", {}, "20");
    world.chain.debt = "105";
    LOGOS_ASSERT_EQ(joined(world.run(ask("close", "0", "110"))), joined(Names { "till", "settle", "settle", "repay", "back", "withdraw", "close", "sweep", "refund" }));
    // Nothing is left on a public account.
    for (const char* id : { "owner", "till" })
        for (const char* asset : { "collateral", "stablecoin" })
            LOGOS_ASSERT(PrivatePath::isZero(word(world.all[id], asset)));
    LOGOS_ASSERT_EQ(word(world.all["owner"], "native"), std::string("0"));
    LOGOS_ASSERT_EQ(word(world.all["back"], "collateral"), std::string("300"));
}

LOGOS_TEST(singleChangesPassThroughThePositionsOwnAccounts)
{
    World world;
    world.add("savings", true, "1000", "500", {});
    LOGOS_ASSERT_EQ(joined(world.run(ask("open", "300"))), joined(Names { "fund", "keep", "supply", "open" }));
    LOGOS_ASSERT_EQ(joined(world.run(ask("deposit", "50"))), joined(Names { "supply", "deposit" }));
    world.run(ask("mint", "0", "100"));
    LOGOS_ASSERT_EQ(joined(world.run(ask("mint", "0", "10"))), joined(Names { "mint" }));
    LOGOS_ASSERT_EQ(joined(world.run(ask("withdraw", "20"))), joined(Names { "back", "withdraw" }));
    world.accounts[PrivatePath::TILL] = "till";
}

// The sources are named nowhere, the owner pays, and only new accounts take anything out.
LOGOS_TEST(takesFromTheLargestAndNeverPaysOutToSavings)
{
    World world;
    world.add("small", true, "20", "100", {});
    world.add("large", true, "1000", "400", {});
    const Plan plan = PrivatePath::plan(ask("open", "450"), world.accounts, world.chain);
    LOGOS_ASSERT_EQ(joined(plan.names()), joined(Names { "fund", "keep", "supply", "supply", "open" }));
    LOGOS_ASSERT_EQ(word(plan.steps[0].request, "feePayerId"), std::string("large"));
    LOGOS_ASSERT_EQ(word(plan.steps[2].request, "amount"), std::string("400"));
    LOGOS_ASSERT_EQ(word(plan.steps[3].request, "amount"), std::string("50"));
    for (int step = 1; step < 5; ++step)
        LOGOS_ASSERT_EQ(word(plan.steps[step].request, "feePayerId"), OWNER);
}

LOGOS_TEST(saysWhatIsMissingAndPlansNothingBehindIt)
{
    World world;
    world.add("savings", true, "1000", "100", {});
    Plan plan = PrivatePath::plan(ask("open", "300"), world.accounts, world.chain);
    LOGOS_ASSERT_EQ(plan.error, std::string("private_collateral_short"));
    LOGOS_ASSERT_EQ(plan.shortBy, std::string("200"));
    world.add("savings", true, "12", "300", {});
    plan = PrivatePath::plan(ask("open", "300"), world.accounts, world.chain);
    LOGOS_ASSERT_EQ(plan.error, std::string("private_native_short"));
}

// A position from public accounts keeps stablecoins on its owner, which then can't take
// the collateral token.
LOGOS_TEST(aPositionOpenedPubliclyIsLeftToThePublicWay)
{
    World world;
    world.add("savings", true, "1000", "100", {});
    world.add(OWNER, false, "1000", {}, "5");
    world.chain.hasPosition = true;
    world.chain.collateral = "10";
    LOGOS_ASSERT_EQ(PrivatePath::plan(ask("deposit", "5"), world.accounts, world.chain).error, std::string("owner_in_use"));
}

// Closed, and the application was gone before the last steps.
LOGOS_TEST(whatIsLeftAfterAClosingIsStillBroughtBack)
{
    World world;
    world.add(OWNER, false, "500", "0", {});
    world.add("till", false, "0", {}, "7");
    LOGOS_ASSERT_EQ(joined(world.run(ask("close"))), joined(Names { "purse", "sweep", "refund" }));
    LOGOS_ASSERT_EQ(joined(PrivatePath::plan(ask("close"), world.accounts, world.chain).names()), joined(Names()));
}

LOGOS_TEST(anOpeningGivenUpComesBack)
{
    World world;
    world.add(OWNER, false, "500", "300", {});
    LOGOS_ASSERT_EQ(joined(world.run(ask("hide"))), joined(Names { "back", "unlock", "refund" }));
}

// The private account that pays for the last step must hold what the network sets aside.
LOGOS_TEST(withoutAPrivatePayerOneFeeStays)
{
    World world;
    world.add(OWNER, false, "500", "0", {});
    world.add("savings", true, "10", {}, {});
    const Plan plan = PrivatePath::plan(ask("hide"), world.accounts, world.chain);
    LOGOS_ASSERT_EQ(joined(plan.names()), joined(Names { "refund" }));
    LOGOS_ASSERT_EQ(word(plan.steps.front().request, "feePayerId"), OWNER);
    LOGOS_ASSERT_EQ(word(plan.steps.front().request, "amount"), std::string("490"));
    world.add("savings", true, "11", {}, {});
    const Plan all = PrivatePath::plan(ask("hide"), world.accounts, world.chain);
    LOGOS_ASSERT_EQ(word(all.steps.front().request, "feePayerId"), std::string("savings"));
    LOGOS_ASSERT_EQ(word(all.steps.front().request, "signerId"), OWNER);
    LOGOS_ASSERT_EQ(word(all.steps.front().request, "amount"), std::string("500"));
}

// A typed amount isn't cut down in silence, and a private account pays where it has to.
LOGOS_TEST(aTypedAmountMovesInFullOrNotAtAll)
{
    World world;
    world.add(OWNER, false, "500", "0", {});
    const auto typed = [&](const char* much) {
        Json request = ask("hide");
        request["assets"] = Names { "native" };
        request["nativeAmount"] = much;
        return PrivatePath::plan(request, world.accounts, world.chain);
    };
    LOGOS_ASSERT_EQ(word(typed("490").steps.front().request, "amount"), std::string("490"));
    LOGOS_ASSERT_EQ(typed("491").error, std::string("a_fee_stays"));
    LOGOS_ASSERT_EQ(typed("491").shortBy, std::string("490"));
    LOGOS_ASSERT_EQ(typed("501").error, std::string("more_than_there_is"));
    LOGOS_ASSERT_EQ(typed("0").error, std::string("not_worth_moving"));
    world.add("savings", true, "11", {}, {});
    for (const char* much : { "491", "500" }) {
        const Plan plan = typed(much);
        LOGOS_ASSERT_EQ(word(plan.steps.front().request, "amount"), std::string(much));
        LOGOS_ASSERT_EQ(word(plan.steps.front().request, "feePayerId"), std::string("savings"));
    }
    // Between one fee and two it can't pay itself.
    world.add(OWNER, false, "15", "0", {});
    LOGOS_ASSERT_EQ(word(typed("12").steps.front().request, "amount"), std::string("12"));
    LOGOS_ASSERT_EQ(word(typed("12").steps.front().request, "feePayerId"), std::string("savings"));
}

// An account with nothing to pay with. Another public account isn't asked: the transaction
// would name both.
LOGOS_TEST(aPrivateAccountPaysForOneThatCannot)
{
    World world;
    world.add(OWNER, false, "0", "300", {});
    world.add("savings", true, "1000", {}, {});
    Json request = ask("hide");
    request["assets"] = Names { "collateral" };
    request["payer"] = "savings";
    for (const Step& step : PrivatePath::plan(request, world.accounts, world.chain).steps) {
        LOGOS_ASSERT_EQ(word(step.request, "feePayerId"), std::string("savings"));
        LOGOS_ASSERT_EQ(word(step.request, "signerId"), OWNER);
    }
    world.add("savings", true, "9", {}, {});
    LOGOS_ASSERT_EQ(PrivatePath::plan(request, world.accounts, world.chain).error, std::string("private_native_short"));
    world.add("savings", true, "1000", {}, {});
    LOGOS_ASSERT_EQ(joined(world.run(request)), joined(Names { "back", "unlock" }));
}

// Nobody can pay for the last step: what then stays in the open is said before.
LOGOS_TEST(aClosingThatCannotBringTheRestBackSaysHowMuchStays)
{
    World world;
    world.add(OWNER, false, "35", "300", {});
    world.add("savings", true, "5", {}, {});
    const Plan plan = PrivatePath::plan(ask("close"), world.accounts, world.chain);
    LOGOS_ASSERT_EQ(joined(plan.names()), joined(Names { "back", "unlock" }));
    LOGOS_ASSERT_EQ(plan.stays, std::string("15"));
    world.add("savings", true, "1000", {}, {});
    LOGOS_ASSERT_EQ(PrivatePath::plan(ask("close"), world.accounts, world.chain).stays, std::string());
}

LOGOS_TEST(lessThanItsOwnFeeIsLeftAndSaidSo)
{
    World world;
    world.add("savings", true, "1000", {}, {});
    world.add(OWNER, false, "6", "0", {});
    Json request = ask("hide");
    request["assets"] = Names { "native" };
    request["estimatedFee"] = "6";
    LOGOS_ASSERT_EQ(PrivatePath::plan(request, world.accounts, world.chain).error, std::string("not_worth_moving"));
    // A closing with that little left is simply done.
    LOGOS_ASSERT_EQ(PrivatePath::plan(ask("close"), world.accounts, world.chain).error, std::string());
    world.add(OWNER, false, "7", "0", {});
    LOGOS_ASSERT_EQ(joined(PrivatePath::plan(request, world.accounts, world.chain).names()), joined(Names { "refund" }));
}

// Moving one thing leaves the others alone, above all the fees of a position.
LOGOS_TEST(movesOnlyWhatWasAskedFor)
{
    World world;
    world.add(OWNER, false, "500", "300", {});
    Json request = ask("hide");
    request["assets"] = Names { "collateral" };
    LOGOS_ASSERT_EQ(joined(world.run(request)), joined(Names { "back", "unlock" }));
    request["assets"] = Names { "native" };
    request["nativeAmount"] = "120";
    const Plan plan = PrivatePath::plan(request, world.accounts, world.chain);
    LOGOS_ASSERT_EQ(joined(plan.names()), joined(Names { "refund" }));
    LOGOS_ASSERT_EQ(word(plan.steps.front().request, "amount"), std::string("120"));
}

// Runs it as the module does: a step is made only if it is the next one and its payer has what the
// network sets aside. What is only for bringing stablecoins back may fall away, and so may the part of
// a second account that turns out not to be needed.
bool goes(World& world, Json request, const std::string& later)
{
    Names left = PrivatePath::plan(request, world.accounts, world.chain).names();
    while (!left.empty()) {
        const Plan now = PrivatePath::plan(request, world.accounts, world.chain);
        const std::string step = left.front();
        left.erase(left.begin());
        // That the unused fees come back is said only if it happens.
        if (now.error.empty() && !in(now.names(), step) && in(Names { "fund", "purse", "sweep" }, step)) continue;
        if (!now.error.empty() || now.steps.empty() || now.steps.front().name != step) {
            std::cout << "at " << step << " now " << joined(now.names()) << " " << now.error << "\n";
            return false;
        }
        const Step& next = now.steps.front();
        const std::string payer = word(next.request, "feePayerId");
        const bool moves = word(next.request, "asset") == "native" && word(next.request, "fromId") == payer;
        const long long has = number(world.all[payer], "native") - (moves ? number(next.request, "amount") : 0);
        const long long aside = next.proof ? std::stoll(payer == OWNER ? later : word(request, "feeEach")) : std::stoll(world.costs[next.name]) * 5 / 4;
        // The network refuses a limit below what it sets aside, and a payer that hasn't got it.
        if (has < aside || std::stoll(next.most) < (next.name == "mint" || next.name == "withdraw" ? aside * 7 / 5 : aside)) {
            std::cout << step << ": has " << has << ", most " << next.most << ", set aside " << aside << "\n";
            return false;
        }
        world.apply(next);
        request["limitEach"] = word(request, "feeEach");
        request["limitPrice"] = word(request, "gasPrice");
    }
    return true;
}

// What steps took on a local chain. An action that may begin must not stop halfway for its
// fees, however little the private account that pays them holds.
LOGOS_TEST(neverBeginsWhatItCannotPayToTheEnd)
{
    const std::map<std::string, std::string> measured {
        { "fund", "5180288" }, { "keep", "337592" }, { "supply", "5275680" }, { "open", "1317664" },
        { "purse", "5308544" }, { "mint", "7157640" }, { "deposit", "589232" }, { "till", "340000" },
        { "settle", "5293696" }, { "repay", "2285000" }, { "back", "5308384" }, { "withdraw", "6792000" },
        { "close", "149056" }, { "sweep", "5293432" }, { "refund", "5181024" } };
    // The same with its money on one private account and spread over three, and without a price.
    for (const char* operation : { "open", "deposit", "repay", "withdraw", "close" })
    for (const int spread : { 1, 3 })
    for (const char* price : { "8", "" }) {
        int began = 0;
        int refused = 0;
        for (int held = 5'000'000; held < 90'000'000; held += 50'000) {
            World world;
            world.costs = measured;
            world.add("savings", true, std::to_string(held - (spread - 1) * (held / 4)), "500", {});
            if (spread > 1) world.add("second", true, std::to_string(held / 4));
            if (spread > 1) world.add("third", true, std::to_string(held / 4));
            world.add("bought", true, "0", {}, "200");
            const bool opens = std::string(operation) == std::string("open");
            if (!opens) {
                world.add(OWNER, false, "0", "0", {});
                world.chain.hasPosition = true;
                world.chain.collateral = "400";
                world.chain.debt = "150";
            }
            Json request = ask(operation, std::string(operation) == std::string("repay") ? "0" : "300",
                                      opens ? "100" : "0");
            if (std::string(operation) == std::string("repay"))
                request["stablecoinAmount"] = "100";
            request["maximumBurn"] = "160";
            request["feeEach"] = "8348000";
            request["estimatedFee"] = "5180024";
            request["gasPrice"] = price;
            const Plan plan = PrivatePath::plan(request, world.accounts, world.chain);
            if (!plan.error.empty()) {
                ++refused;
                // The advice gets the person out, also when a private account pays for the move.
                LOGOS_ASSERT_EQ(plan.error, std::string("private_native_short"));
                world.add("savings", true, PrivatePath::difference(word(world.all["savings"], "native"), "5180024"), "500", {});
                world.add("moved", true, plan.shortBy);
                LOGOS_ASSERT_EQ(PrivatePath::plan(request, world.accounts, world.chain).error, std::string());
                continue;
            }
            ++began;
            LOGOS_ASSERT(goes(world, request, "8434163"));
            LOGOS_ASSERT_EQ(world.chain.hasPosition, std::string(operation) != std::string("close"));
        }
        LOGOS_ASSERT(began > 0 && refused > 0);
    }
}

// The account of a position opened on the public testnet on 1 January 2027, after its wallet was
// restored: none of its receiving accounts is known any more. It was refused for its fees, because
// the small public steps counted as half a proven transfer each.
LOGOS_TEST(aRestoredPositionClosesWithWhatItHas)
{
    for (const bool second : { false, true }) {
        World world;
        world.costs = { { "fund", "5180288" }, { "till", "337592" }, { "settle", "5275680" }, { "repay", "2193288" }, { "back", "5308384" },
            { "withdraw", "6781784" }, { "close", "149056" }, { "purse", "5290920" }, { "sweep", "5293432" }, { "refund", "5181024" } };
        world.add("change1", true, "20911263");
        if (second) world.add("change2", true, "11000000");
        world.add("minted", true, "0", {}, "200");
        world.add("earlier", true, "0", {}, "1");
        world.add(OWNER, false, "39601183", "0", {});
        world.chain.hasPosition = true;
        world.chain.collateral = "600";
        world.chain.debt = "200";
        Json request = ask("close");
        request["maximumBurn"] = "201";
        request["feeEach"] = "8390525";
        request["estimatedFee"] = "5163400";
        // Without the price of gas the steps that aren't proven count too high for one account.
        LOGOS_ASSERT_EQ(PrivatePath::plan(request, world.accounts, world.chain).error, std::string(second ? "" : "private_native_short"));
        request["gasPrice"] = "8";
        const Plan plan = PrivatePath::plan(request, world.accounts, world.chain);
        // With one private account nobody is left to pay for bringing the unused fees back.
        LOGOS_ASSERT_EQ(joined(plan.names()), std::string("fund till settle settle repay back withdraw close purse sweep") + (second ? " refund" : ""));
        // What it costs, to a twentieth.
        LOGOS_ASSERT_EQ(plan.fees, std::string(second ? "46698500" : "41535100"));
        LOGOS_ASSERT(goes(world, request, "8434163"));
        LOGOS_ASSERT(!world.chain.hasPosition);
        LOGOS_ASSERT_EQ(word(world.all["back"], "collateral"), std::string("600"));
        LOGOS_ASSERT_EQ(number(world.all[OWNER], "native") == 0, second);
    }
}

// An account with nothing for its closing gets it, and gives back what wasn't used.
LOGOS_TEST(aClosingThatNeedsFeesGivesTheRestBack)
{
    for (const char* has : { "0", "1", "40", "200" }) {
        World world;
        world.add("savings", true, "1000", "0", "500");
        world.add(OWNER, false, has, "0", {});
        world.chain.hasPosition = true;
        world.chain.collateral = "300";
        world.chain.debt = "100";
        Json request = ask("close");
        request["maximumBurn"] = "110";
        const Names steps = world.run(request);
        LOGOS_ASSERT(steps.back() == "refund");
        LOGOS_ASSERT(number(world.all[OWNER], "native") <= 3);
    }
}

// What the person is told before it starts is what then happens, if the fees are as expected.
LOGOS_TEST(whatIsSaidAboutTheMoneyIsWhatHappens)
{
    const std::map<std::string, std::string> usual { { "fund", "20" }, { "keep", "10" }, { "supply", "20" }, { "open", "10" },
        { "purse", "20" }, { "mint", "30" }, { "deposit", "10" }, { "back", "20" }, { "withdraw", "30" } };
    World world;
    world.costs = usual;
    world.add("savings", true, "100000", "900", {});
    const auto funds = [&] { return number(world.all["savings"], "native"); };
    const auto stays = [&] { return number(world.all[OWNER], "native"); };
    for (Json request : { ask("open", "300", "100"), ask("deposit", "100"), ask("withdraw", "50") }) {
        request["feeEach"] = "32";
        request["estimatedFee"] = "20";
        const Plan plan = PrivatePath::plan(request, world.accounts, world.chain);
        const long long had = funds(), owned = stays();
        LOGOS_ASSERT(world.run(request).size() > 1);
        LOGOS_ASSERT_EQ(std::stoll(plan.leaves), had - funds());
        LOGOS_ASSERT_EQ(std::stoll(plan.stays), stays());
        LOGOS_ASSERT_EQ(std::stoll(plan.fees), had + owned - funds() - stays());
    }
    // Nothing is said to stay where everything is taken away.
    LOGOS_ASSERT_EQ(PrivatePath::plan(ask("close"), world.accounts, world.chain).stays, std::string());
    // A plan that can't begin promises nothing.
    World poor;
    poor.add("savings", true, "1", "900", {});
    LOGOS_ASSERT_EQ(PrivatePath::plan(ask("open", "300"), poor.accounts, poor.chain).leaves, std::string());
}

// The price of a fee rises while an action runs. Before each step the network's refusal, or the
// module's, comes before anything is proven or sent if the payer can't cover what is set aside.
// Then the action goes on from there at the new price, and everything comes back at the end.
// Always the same 90 cases: nothing in them is drawn by chance.
LOGOS_TEST(aFeeThatRisesInBetweenStrandsNothing)
{
    const std::map<std::string, int> measured { { "fund", 5180288 }, { "keep", 337592 }, { "supply", 5275680 }, { "open", 1317664 },
        { "purse", 5308544 }, { "mint", 7157640 }, { "till", 340000 }, { "settle", 5293696 }, { "repay", 2285000 },
        { "back", 5308384 }, { "unlock", 5294000 }, { "withdraw", 6792000 }, { "close", 147000 }, { "sweep", 5293000 },
        { "hidecoins", 5294000 }, { "refund", 5181000 } };
    int stopped = 0, through = 0;
    std::map<std::string, int> ends;
    for (const int percent : { 100, 110, 125, 150, 200, 400 })
        for (int rises = 1; rises < 6; ++rises) // before which step
            for (const int room : { 0, 20'000'000, 200'000'000 }) {
                World world;
                world.add("bought", true, "0", {}, "200");
                Json request = ask("open", "300", "100");
                request["feeEach"] = "8348000";
                request["estimatedFee"] = "5180024";
                // The least it can begin with, and more.
                int held = 20'000'000;
                for (;; held += 50'000) {
                    world.add("savings", true, std::to_string(held), "500", {});
                    if (PrivatePath::plan(request, world.accounts, world.chain).error.empty()) break;
                }
                world.add("savings", true, std::to_string(held + room), "500", {});
                long long put = held + room, paid = 0;
                // As the app does it: the steps are fixed at the start, and each is sent only
                // if it is still the next one.
                const auto run = [&](Json asked, int& sent) {
                    Names planned = PrivatePath::plan(asked, world.accounts, world.chain).names();
                    while (true) {
                        const Plan now = PrivatePath::plan(asked, world.accounts, world.chain);
                        if (!now.error.empty() || planned.empty()) return now.error;
                        static const Names cleaning { "purse", "sweep", "refund" };
                        const std::string step = planned.front();
                        planned.erase(planned.begin());
                        if ((now.steps.empty() ? std::string() : now.steps.front().name) != step) {
                            if (in(cleaning, step) && !in(now.names(), step)
                                && (now.steps.empty() || in(cleaning, now.names().front()))) continue;
                            return (now.steps.empty() ? std::string() : now.steps.front().name) == "fund" ? std::string("fees_went_up") : "DIFFERENT " + step + " " + joined(now.names());
                        }
                        const int price = sent >= rises ? percent : 100;
                        const Step& next = now.steps.front();
                        const long long has = number(world.all[word(next.request, "feePayerId")], "native");
                        const bool moves = word(next.request, "asset") == "native" && next.method == "transferFunds"
                            && word(next.request, "fromId") == word(next.request, "feePayerId");
                        if (has - (moves ? number(next.request, "amount") : 0) < (word(next.request, "feePayerId") == OWNER ? 8434163LL : 8348000LL) * price / 100)
                            return std::string("fee_payer_short");
                        const long long fee = (long long)measured.at(next.name) * price / 100;
                        world.costs[next.name] = std::to_string(fee);
                        world.apply(next);
                        paid += fee;
                        ++sent;
                    }
                };
                int step = 0;
                std::string why = run(request, step);
                LOGOS_ASSERT(why.empty() || why == "fee_payer_short" || why == "private_native_short" || why == "fees_went_up");
                ++ends[why.empty() ? why : why + " at " + std::to_string(percent) + " %"];
                why.empty() ? ++through : ++stopped;
                // At the new price, with more money if there isn't enough; first the opening,
                // then the closing.
                request["feeEach"] = std::to_string(8434163LL * percent / 100);
                request["estimatedFee"] = std::to_string(5180024LL * percent / 100);
                world.add("later", true, "400000000");
                put += 400'000'000;
                const std::string afterwards = run(request, step);
                LOGOS_ASSERT(afterwards.empty());
                LOGOS_ASSERT_EQ(world.chain.collateral, std::string("300"));
                LOGOS_ASSERT_EQ(world.chain.debt, std::string("100"));
                Json closing = request;
                closing["operation"] = "close";
                closing["collateralAmount"] = "0";
                closing["maximumBurn"] = "100";
                const std::string closed = run(closing, step);
                LOGOS_ASSERT(closed.empty());
                LOGOS_ASSERT(!world.chain.hasPosition);
                long long left = 0, back = 0, coins = 0;
                for (const std::string& id : std::as_const(world.privates)) {
                    left += number(world.all[id], "native");
                    back += number(world.all[id], "collateral");
                    coins += number(world.all[id], "stablecoin");
                }
                LOGOS_ASSERT_EQ(back, 500);
                LOGOS_ASSERT_EQ(coins, 200);
                // All but the fees, and nothing waits on the position's account.
                const long long rest = number(world.all[OWNER], "native");
                LOGOS_ASSERT_EQ(left + rest + paid, put);
                LOGOS_ASSERT_EQ(rest, 0);
            }
    LOGOS_ASSERT(stopped > 0 && through > 0);
    std::cout << through << " went through, " << stopped << " stopped before a step and went on\n";
}

// The amount is public. With the payer's balance in it, it would tell that balance.
LOGOS_TEST(whatThePositionGetsForFeesDoesNotFollowWhatThePayerHolds)
{
    std::set<std::string> seen;
    for (int held = 0; held < 400; ++held) {
        World world;
        world.add("savings", true, std::to_string(held), "500", {});
        const Plan plan = PrivatePath::plan(ask("open", "300"), world.accounts, world.chain);
        if (plan.error.empty())
            seen.insert(word(plan.steps.front().request, "amount"));
        else
            LOGOS_ASSERT_EQ(plan.error, std::string("private_native_short"));
    }
    LOGOS_ASSERT_EQ(seen.size(), std::size_t(3));
}

// An account that is made and never used is one a restore counts as the end.
LOGOS_TEST(makesOnlyTheAccountsItUses)
{
    World world;
    world.add(OWNER, false, "500", "300", {});
    LOGOS_ASSERT_EQ(joined(PrivatePath::accountsFor(ask("hide"), world.chain)), joined(Names { PrivatePath::CHANGE, PrivatePath::BACK }));
    world.chain.hasPosition = true;
    world.chain.collateral = "300";
    world.chain.debt = "0";
    world.add(OWNER, false, "500", "0", {});
    LOGOS_ASSERT_EQ(joined(PrivatePath::accountsFor(ask("close"), world.chain)), joined(Names { PrivatePath::CHANGE, PrivatePath::BACK }));
    world.chain.debt = "5";
    LOGOS_ASSERT_EQ(PrivatePath::accountsFor(ask("close"), world.chain).size(), std::size_t(4));
    // Stablecoins left on the account repayments go through.
    Json request = ask("hide");
    request["accounts"] = Json { { PrivatePath::TILL, "till" } };
    world.add(OWNER, false, "500", "0", {});
    world.add("till", false, "0", {}, "7");
    LOGOS_ASSERT_EQ(joined(PrivatePath::accountsFor(request, world.chain)), joined(Names { PrivatePath::CHANGE, PrivatePath::COINS }));
}

LOGOS_TEST(amountsUpToTheLargest)
{
    const std::string largest = "340282366920938463463374607431768211455";
    LOGOS_ASSERT_EQ(PrivatePath::difference(largest, "1"), std::string("340282366920938463463374607431768211454"));
    LOGOS_ASSERT_EQ(PrivatePath::sum("99999999999999999999", "1"), std::string("100000000000000000000"));
    LOGOS_ASSERT(PrivatePath::isZero("340282366920938463463374607431768211456"));
    LOGOS_ASSERT(PrivatePath::isZero("-1"));
    LOGOS_ASSERT(PrivatePath::isZero(""));
}
