// Tests for the reference book. Every expected value was worked out by hand
// from a small example, never computed by the code under test.
//
// dump() turns one symbol's book into text so a whole book can be compared in
// one line. Format:  B <best bid> ... | A <best ask> ...
// Each level is  price[ref:shares,ref:shares]  with the oldest order first.
// A side with no orders is written as a dash.
//   Example:  B 101[2:50] 100[1:100,3:20] | A 105[4:10]
#include <gtest/gtest.h>

#include <cstring>
#include <string>

#include "itch/reference_book.hpp"

using itch::AddOrder;
using itch::BookError;
using itch::OrderCancel;
using itch::OrderDelete;
using itch::OrderExecuted;
using itch::OrderExecutedWithPrice;
using itch::OrderReplace;
using itch::ReferenceBook;
using itch::Side;

namespace {

// ---- Message builders ---------------------------------------------------------

AddOrder add_msg(std::uint16_t locate, std::uint64_t ref, Side side, std::uint32_t shares,
                 std::uint32_t price, const char* stock = "AAPL    ", bool attributed = false) {
    AddOrder m;
    m.header.stock_locate = locate;
    m.order_ref = ref;
    m.side = side;
    m.shares = shares;
    m.price = price;
    m.attributed = attributed;
    std::memcpy(m.stock, stock, 8);
    return m;
}

OrderExecuted exec_msg(std::uint16_t locate, std::uint64_t ref, std::uint32_t shares) {
    OrderExecuted m;
    m.header.stock_locate = locate;
    m.order_ref = ref;
    m.executed_shares = shares;
    return m;
}

OrderExecutedWithPrice exec_price_msg(std::uint16_t locate, std::uint64_t ref, std::uint32_t shares,
                                      std::uint32_t execution_price, bool printable) {
    OrderExecutedWithPrice m;
    m.header.stock_locate = locate;
    m.order_ref = ref;
    m.executed_shares = shares;
    m.execution_price = execution_price;
    m.printable = printable;
    return m;
}

OrderCancel cancel_msg(std::uint16_t locate, std::uint64_t ref, std::uint32_t shares) {
    OrderCancel m;
    m.header.stock_locate = locate;
    m.order_ref = ref;
    m.cancelled_shares = shares;
    return m;
}

OrderDelete delete_msg(std::uint16_t locate, std::uint64_t ref) {
    OrderDelete m;
    m.header.stock_locate = locate;
    m.order_ref = ref;
    return m;
}

OrderReplace replace_msg(std::uint16_t locate, std::uint64_t old_ref, std::uint64_t new_ref,
                         std::uint32_t shares, std::uint32_t price) {
    OrderReplace m;
    m.header.stock_locate = locate;
    m.original_order_ref = old_ref;
    m.new_order_ref = new_ref;
    m.shares = shares;
    m.price = price;
    return m;
}

// ---- dump ---------------------------------------------------------------------

std::string side_text(const ReferenceBook& book, std::uint16_t locate, Side side) {
    std::vector<itch::LevelInfo> levels = book.levels(locate, side);
    if (levels.empty()) {
        return "-";
    }
    std::string text;
    for (std::size_t i = 0; i < levels.size(); i++) {
        if (i > 0) {
            text += " ";
        }
        text += std::to_string(levels[i].price) + "[";
        std::vector<itch::QueuedOrder> queue = book.queue_at(locate, side, levels[i].price);
        for (std::size_t j = 0; j < queue.size(); j++) {
            if (j > 0) {
                text += ",";
            }
            text += std::to_string(queue[j].ref) + ":" + std::to_string(queue[j].shares);
        }
        text += "]";
    }
    return text;
}

std::string dump(const ReferenceBook& book, std::uint16_t locate = 1) {
    return "B " + side_text(book, locate, Side::Buy) + " | A " + side_text(book, locate, Side::Sell);
}

}  // namespace

// ================================================================================
// Add (A and F)
// ================================================================================

TEST(RefBookAdd, BuyOrderBecomesTheBestBid) {
    ReferenceBook book;
    EXPECT_EQ(book.add(add_msg(1, 1, Side::Buy, 100, 50)), BookError::None);

    ASSERT_TRUE(book.best_bid(1).has_value());
    EXPECT_EQ(book.best_bid(1)->price, 50u);
    EXPECT_EQ(book.best_bid(1)->total_shares, 100u);
    EXPECT_EQ(book.best_bid(1)->order_count, 1u);
    EXPECT_FALSE(book.best_ask(1).has_value());
    EXPECT_EQ(book.live_orders(), 1u);
    EXPECT_EQ(dump(book), "B 50[1:100] | A -");

    std::optional<itch::OrderInfo> info = book.find_order(1);
    ASSERT_TRUE(info.has_value());
    EXPECT_EQ(info->locate, 1u);
    EXPECT_EQ(info->side, Side::Buy);
    EXPECT_EQ(info->price, 50u);
    EXPECT_EQ(info->shares, 100u);
    EXPECT_EQ(std::string(info->stock, 8), "AAPL    ");
}

TEST(RefBookAdd, SellOrderBecomesTheBestAsk) {
    ReferenceBook book;
    EXPECT_EQ(book.add(add_msg(1, 2, Side::Sell, 70, 60)), BookError::None);
    EXPECT_FALSE(book.best_bid(1).has_value());
    ASSERT_TRUE(book.best_ask(1).has_value());
    EXPECT_EQ(book.best_ask(1)->price, 60u);
    EXPECT_EQ(dump(book), "B - | A 60[2:70]");
}

TEST(RefBookAdd, OrdersAtOnePriceStayInTimeOrder) {
    ReferenceBook book;
    book.add(add_msg(1, 1, Side::Buy, 10, 100));
    book.add(add_msg(1, 2, Side::Buy, 20, 100));
    book.add(add_msg(1, 3, Side::Buy, 5, 100));
    EXPECT_EQ(dump(book), "B 100[1:10,2:20,3:5] | A -");
    EXPECT_EQ(book.best_bid(1)->total_shares, 35u);
    EXPECT_EQ(book.best_bid(1)->order_count, 3u);
}

TEST(RefBookAdd, BidsAreListedHighestPriceFirst) {
    ReferenceBook book;
    book.add(add_msg(1, 1, Side::Buy, 10, 100));
    book.add(add_msg(1, 2, Side::Buy, 20, 102));
    book.add(add_msg(1, 3, Side::Buy, 30, 101));
    EXPECT_EQ(dump(book), "B 102[2:20] 101[3:30] 100[1:10] | A -");
    EXPECT_EQ(book.best_bid(1)->price, 102u);
}

TEST(RefBookAdd, AsksAreListedLowestPriceFirst) {
    ReferenceBook book;
    book.add(add_msg(1, 1, Side::Sell, 10, 105));
    book.add(add_msg(1, 2, Side::Sell, 20, 103));
    book.add(add_msg(1, 3, Side::Sell, 30, 104));
    EXPECT_EQ(dump(book), "B - | A 103[2:20] 104[3:30] 105[1:10]");
    EXPECT_EQ(book.best_ask(1)->price, 103u);
}

TEST(RefBookAdd, EachLocateHasItsOwnBook) {
    ReferenceBook book;
    book.add(add_msg(1, 1, Side::Buy, 10, 100));
    book.add(add_msg(2, 2, Side::Buy, 20, 100, "MSFT    "));
    EXPECT_EQ(dump(book, 1), "B 100[1:10] | A -");
    EXPECT_EQ(dump(book, 2), "B 100[2:20] | A -");
    EXPECT_EQ(dump(book, 3), "B - | A -");
    EXPECT_FALSE(book.best_bid(3).has_value());
    std::vector<std::uint16_t> expected = {1, 2};
    EXPECT_EQ(book.locates(), expected);
}

TEST(RefBookAdd, AttributedAddWorksLikeAnyOther) {
    ReferenceBook book;
    EXPECT_EQ(book.add(add_msg(1, 1, Side::Sell, 10, 100, "AAPL    ", true)), BookError::None);
    EXPECT_EQ(dump(book), "B - | A 100[1:10]");
}

TEST(RefBookAdd, DuplicateReferenceIsRejectedAndNothingChanges) {
    ReferenceBook book;
    book.add(add_msg(1, 1, Side::Buy, 10, 100));

    // Same reference, different side and price.
    EXPECT_EQ(book.add(add_msg(1, 1, Side::Sell, 5, 200)), BookError::DuplicateReference);
    EXPECT_EQ(dump(book), "B 100[1:10] | A -");

    // Same reference in another symbol. References are shared by all symbols.
    EXPECT_EQ(book.add(add_msg(2, 1, Side::Buy, 5, 100)), BookError::DuplicateReference);
    EXPECT_EQ(dump(book, 2), "B - | A -");
    EXPECT_EQ(book.live_orders(), 1u);

    // A failed add must not leave an empty book behind for locate 2.
    std::vector<std::uint16_t> expected = {1};
    EXPECT_EQ(book.locates(), expected);
}

TEST(RefBookAdd, ZeroSharesIsRejected) {
    ReferenceBook book;
    EXPECT_EQ(book.add(add_msg(1, 1, Side::Buy, 0, 100)), BookError::ZeroShares);
    EXPECT_EQ(book.live_orders(), 0u);
    EXPECT_TRUE(book.locates().empty());
}

// ================================================================================
// Execute (E)
// ================================================================================

TEST(RefBookExecute, PartialExecutionKeepsTheQueuePlace) {
    ReferenceBook book;
    book.add(add_msg(1, 1, Side::Buy, 100, 100));
    book.add(add_msg(1, 2, Side::Buy, 50, 100));
    EXPECT_EQ(book.execute(exec_msg(1, 1, 30)), BookError::None);
    EXPECT_EQ(dump(book), "B 100[1:70,2:50] | A -");
}

TEST(RefBookExecute, FullExecutionRemovesTheOrderAndTheEmptyLevel) {
    ReferenceBook book;
    book.add(add_msg(1, 1, Side::Buy, 100, 100));
    EXPECT_EQ(book.execute(exec_msg(1, 1, 100)), BookError::None);
    EXPECT_FALSE(book.find_order(1).has_value());
    EXPECT_EQ(book.live_orders(), 0u);
    EXPECT_FALSE(book.best_bid(1).has_value());
    EXPECT_EQ(dump(book), "B - | A -");
}

TEST(RefBookExecute, FullExecutionLeavesOtherOrdersAtTheLevel) {
    ReferenceBook book;
    book.add(add_msg(1, 1, Side::Buy, 10, 100));
    book.add(add_msg(1, 2, Side::Buy, 20, 100));
    book.add(add_msg(1, 3, Side::Buy, 30, 100));
    EXPECT_EQ(book.execute(exec_msg(1, 2, 20)), BookError::None);
    EXPECT_EQ(dump(book), "B 100[1:10,3:30] | A -");
}

TEST(RefBookExecute, SeveralExecutionsAddUp) {
    ReferenceBook book;
    book.add(add_msg(1, 1, Side::Buy, 100, 100));
    book.execute(exec_msg(1, 1, 30));
    book.execute(exec_msg(1, 1, 30));
    EXPECT_EQ(dump(book), "B 100[1:40] | A -");
    EXPECT_EQ(book.execute(exec_msg(1, 1, 40)), BookError::None);
    EXPECT_EQ(dump(book), "B - | A -");
}

TEST(RefBookExecute, WorksOnTheSellSide) {
    ReferenceBook book;
    book.add(add_msg(1, 1, Side::Sell, 50, 200));
    EXPECT_EQ(book.execute(exec_msg(1, 1, 20)), BookError::None);
    EXPECT_EQ(dump(book), "B - | A 200[1:30]");
}

TEST(RefBookExecute, MoreThanTheRemainingSharesIsRejected) {
    ReferenceBook book;
    book.add(add_msg(1, 1, Side::Buy, 100, 100));
    EXPECT_EQ(book.execute(exec_msg(1, 1, 101)), BookError::TooManyShares);
    EXPECT_EQ(dump(book), "B 100[1:100] | A -");

    book.execute(exec_msg(1, 1, 60));
    EXPECT_EQ(book.execute(exec_msg(1, 1, 41)), BookError::TooManyShares);
    EXPECT_EQ(dump(book), "B 100[1:40] | A -");
}

TEST(RefBookExecute, UnknownReferenceIsRejected) {
    ReferenceBook book;
    book.add(add_msg(1, 1, Side::Buy, 100, 100));
    EXPECT_EQ(book.execute(exec_msg(1, 99, 10)), BookError::UnknownReference);
    EXPECT_EQ(dump(book), "B 100[1:100] | A -");

    // A fully executed order is gone, so a second execution is unknown.
    book.execute(exec_msg(1, 1, 100));
    EXPECT_EQ(book.execute(exec_msg(1, 1, 1)), BookError::UnknownReference);
}

TEST(RefBookExecute, WrongLocateIsRejected) {
    ReferenceBook book;
    book.add(add_msg(1, 1, Side::Buy, 100, 100));
    EXPECT_EQ(book.execute(exec_msg(2, 1, 10)), BookError::LocateMismatch);
    EXPECT_EQ(dump(book), "B 100[1:100] | A -");
}

TEST(RefBookExecute, ZeroSharesIsRejected) {
    ReferenceBook book;
    book.add(add_msg(1, 1, Side::Buy, 100, 100));
    EXPECT_EQ(book.execute(exec_msg(1, 1, 0)), BookError::ZeroShares);
    EXPECT_EQ(dump(book), "B 100[1:100] | A -");
}

TEST(RefBookExecute, ReferenceProblemsAreReportedBeforeLocateAndShareProblems) {
    ReferenceBook book;
    book.add(add_msg(1, 1, Side::Buy, 100, 100));
    // Unknown reference and zero shares: the reference problem wins.
    EXPECT_EQ(book.execute(exec_msg(1, 99, 0)), BookError::UnknownReference);
    // Wrong locate and too many shares: the locate problem wins.
    EXPECT_EQ(book.execute(exec_msg(2, 1, 500)), BookError::LocateMismatch);
    // Zero shares is reported before too many shares can matter.
    EXPECT_EQ(book.execute(exec_msg(1, 1, 0)), BookError::ZeroShares);
}

// ================================================================================
// Execute with price (C)
// ================================================================================

TEST(RefBookExecuteWithPrice, UsesTheOrdersOwnPriceNotTheExecutionPrice) {
    ReferenceBook book;
    book.add(add_msg(1, 1, Side::Buy, 100, 100));
    // Executed at 150, but the order rests at 100.
    EXPECT_EQ(book.execute_with_price(exec_price_msg(1, 1, 40, 150, true)), BookError::None);
    EXPECT_EQ(dump(book), "B 100[1:60] | A -");
    EXPECT_EQ(book.levels(1, Side::Buy).size(), 1u);  // no level was made at 150
    EXPECT_EQ(book.levels(1, Side::Sell).size(), 0u);
}

TEST(RefBookExecuteWithPrice, PrintableDoesNotChangeTheBook) {
    ReferenceBook printed;
    ReferenceBook not_printed;
    printed.add(add_msg(1, 1, Side::Sell, 100, 100));
    not_printed.add(add_msg(1, 1, Side::Sell, 100, 100));
    printed.execute_with_price(exec_price_msg(1, 1, 25, 90, true));
    not_printed.execute_with_price(exec_price_msg(1, 1, 25, 90, false));
    EXPECT_EQ(dump(printed), "B - | A 100[1:75]");
    EXPECT_EQ(dump(not_printed), "B - | A 100[1:75]");
}

TEST(RefBookExecuteWithPrice, FullExecutionRemovesTheOrder) {
    ReferenceBook book;
    book.add(add_msg(1, 1, Side::Buy, 100, 100));
    EXPECT_EQ(book.execute_with_price(exec_price_msg(1, 1, 100, 7, true)), BookError::None);
    EXPECT_EQ(dump(book), "B - | A -");
    EXPECT_EQ(book.live_orders(), 0u);
}

TEST(RefBookExecuteWithPrice, ErrorsLeaveTheBookUnchanged) {
    ReferenceBook book;
    book.add(add_msg(1, 1, Side::Buy, 100, 100));
    EXPECT_EQ(book.execute_with_price(exec_price_msg(1, 9, 10, 100, true)), BookError::UnknownReference);
    EXPECT_EQ(book.execute_with_price(exec_price_msg(2, 1, 10, 100, true)), BookError::LocateMismatch);
    EXPECT_EQ(book.execute_with_price(exec_price_msg(1, 1, 0, 100, true)), BookError::ZeroShares);
    EXPECT_EQ(book.execute_with_price(exec_price_msg(1, 1, 101, 100, true)), BookError::TooManyShares);
    EXPECT_EQ(dump(book), "B 100[1:100] | A -");
}

// ================================================================================
// Cancel (X)
// ================================================================================

TEST(RefBookCancel, PartialCancelReducesSharesAndKeepsTheQueuePlace) {
    ReferenceBook book;
    book.add(add_msg(1, 1, Side::Buy, 100, 100));
    book.add(add_msg(1, 2, Side::Buy, 50, 100));
    EXPECT_EQ(book.cancel(cancel_msg(1, 1, 25)), BookError::None);
    EXPECT_EQ(dump(book), "B 100[1:75,2:50] | A -");
    EXPECT_TRUE(book.find_order(1).has_value());
}

TEST(RefBookCancel, CancellingEverythingRemovesTheOrderAndLevel) {
    ReferenceBook book;
    book.add(add_msg(1, 1, Side::Sell, 100, 200));
    EXPECT_EQ(book.cancel(cancel_msg(1, 1, 100)), BookError::None);
    EXPECT_FALSE(book.find_order(1).has_value());
    EXPECT_EQ(dump(book), "B - | A -");
}

TEST(RefBookCancel, ErrorsLeaveTheBookUnchanged) {
    ReferenceBook book;
    book.add(add_msg(1, 1, Side::Buy, 100, 100));
    EXPECT_EQ(book.cancel(cancel_msg(1, 1, 101)), BookError::TooManyShares);
    EXPECT_EQ(book.cancel(cancel_msg(1, 9, 10)), BookError::UnknownReference);
    EXPECT_EQ(book.cancel(cancel_msg(2, 1, 10)), BookError::LocateMismatch);
    EXPECT_EQ(book.cancel(cancel_msg(1, 1, 0)), BookError::ZeroShares);
    EXPECT_EQ(dump(book), "B 100[1:100] | A -");
}

// ================================================================================
// Delete (D)
// ================================================================================

TEST(RefBookDelete, RemovesTheOrderAndTheOthersKeepTheirOrder) {
    ReferenceBook book;
    book.add(add_msg(1, 1, Side::Buy, 10, 100));
    book.add(add_msg(1, 2, Side::Buy, 20, 100));
    book.add(add_msg(1, 3, Side::Buy, 30, 100));
    EXPECT_EQ(book.remove(delete_msg(1, 2)), BookError::None);
    EXPECT_EQ(dump(book), "B 100[1:10,3:30] | A -");
    EXPECT_FALSE(book.find_order(2).has_value());
    EXPECT_EQ(book.live_orders(), 2u);
}

TEST(RefBookDelete, LastOrderAtALevelRemovesTheLevel) {
    ReferenceBook book;
    book.add(add_msg(1, 1, Side::Buy, 10, 100));
    book.add(add_msg(1, 2, Side::Buy, 20, 101));
    EXPECT_EQ(book.remove(delete_msg(1, 2)), BookError::None);
    EXPECT_EQ(dump(book), "B 100[1:10] | A -");
    EXPECT_EQ(book.best_bid(1)->price, 100u);
}

TEST(RefBookDelete, RemovesAllRemainingSharesAfterAPartialFill) {
    ReferenceBook book;
    book.add(add_msg(1, 1, Side::Sell, 100, 200));
    book.execute(exec_msg(1, 1, 60));
    EXPECT_EQ(book.remove(delete_msg(1, 1)), BookError::None);
    EXPECT_EQ(dump(book), "B - | A -");
}

TEST(RefBookDelete, ErrorsLeaveTheBookUnchanged) {
    ReferenceBook book;
    book.add(add_msg(1, 1, Side::Buy, 10, 100));
    EXPECT_EQ(book.remove(delete_msg(1, 9)), BookError::UnknownReference);
    EXPECT_EQ(book.remove(delete_msg(2, 1)), BookError::LocateMismatch);
    EXPECT_EQ(dump(book), "B 100[1:10] | A -");

    EXPECT_EQ(book.remove(delete_msg(1, 1)), BookError::None);
    EXPECT_EQ(book.remove(delete_msg(1, 1)), BookError::UnknownReference);  // already gone
}

TEST(RefBookDelete, AReferenceCanBeUsedAgainAfterItIsRemoved) {
    ReferenceBook book;
    book.add(add_msg(1, 1, Side::Buy, 10, 100));
    book.remove(delete_msg(1, 1));
    EXPECT_EQ(book.add(add_msg(1, 1, Side::Sell, 5, 300)), BookError::None);
    EXPECT_EQ(dump(book), "B - | A 300[1:5]");
}

// ================================================================================
// Replace (U)
// ================================================================================

TEST(RefBookReplace, MovesTheOrderAndCopiesSideAndStock) {
    ReferenceBook book;
    book.add(add_msg(1, 1, Side::Sell, 100, 200, "MSFT    "));
    EXPECT_EQ(book.replace(replace_msg(1, 1, 2, 80, 210)), BookError::None);

    EXPECT_FALSE(book.find_order(1).has_value());
    EXPECT_EQ(dump(book), "B - | A 210[2:80]");
    std::optional<itch::OrderInfo> info = book.find_order(2);
    ASSERT_TRUE(info.has_value());
    EXPECT_EQ(info->side, Side::Sell);
    EXPECT_EQ(std::string(info->stock, 8), "MSFT    ");
    EXPECT_EQ(info->price, 210u);
    EXPECT_EQ(info->shares, 80u);
    EXPECT_EQ(info->locate, 1u);
}

TEST(RefBookReplace, AtTheSamePriceTheNewOrderGoesToTheBackOfTheQueue) {
    ReferenceBook book;
    book.add(add_msg(1, 1, Side::Buy, 10, 100));
    book.add(add_msg(1, 2, Side::Buy, 20, 100));
    book.add(add_msg(1, 3, Side::Buy, 30, 100));

    book.replace(replace_msg(1, 1, 4, 15, 100));
    EXPECT_EQ(dump(book), "B 100[2:20,3:30,4:15] | A -");

    // Replacing the order that is already last still gives a new reference.
    book.replace(replace_msg(1, 4, 5, 16, 100));
    EXPECT_EQ(dump(book), "B 100[2:20,3:30,5:16] | A -");
}

TEST(RefBookReplace, TheNewShareCountIsTheTotalNotAnAddition) {
    ReferenceBook book;
    book.add(add_msg(1, 1, Side::Buy, 100, 100));
    book.execute(exec_msg(1, 1, 60));  // 40 left
    book.replace(replace_msg(1, 1, 2, 70, 100));
    EXPECT_EQ(dump(book), "B 100[2:70] | A -");

    book.replace(replace_msg(1, 2, 3, 5, 100));  // a smaller size is fine too
    EXPECT_EQ(dump(book), "B 100[3:5] | A -");
}

TEST(RefBookReplace, EmptyOldLevelIsRemoved) {
    ReferenceBook book;
    book.add(add_msg(1, 1, Side::Buy, 10, 100));
    book.replace(replace_msg(1, 1, 2, 10, 101));
    EXPECT_EQ(dump(book), "B 101[2:10] | A -");
    EXPECT_EQ(book.levels(1, Side::Buy).size(), 1u);
}

TEST(RefBookReplace, OtherOrdersAtTheOldLevelStay) {
    ReferenceBook book;
    book.add(add_msg(1, 1, Side::Buy, 10, 100));
    book.add(add_msg(1, 2, Side::Buy, 20, 100));
    book.replace(replace_msg(1, 1, 3, 30, 101));
    EXPECT_EQ(dump(book), "B 101[3:30] 100[2:20] | A -");
}

TEST(RefBookReplace, ChainOfReplacesLeavesOnlyTheLastOrder) {
    ReferenceBook book;
    book.add(add_msg(1, 1, Side::Buy, 10, 100));
    book.replace(replace_msg(1, 1, 2, 11, 101));
    book.replace(replace_msg(1, 2, 3, 12, 102));
    EXPECT_EQ(book.live_orders(), 1u);
    EXPECT_FALSE(book.find_order(1).has_value());
    EXPECT_FALSE(book.find_order(2).has_value());
    EXPECT_EQ(dump(book), "B 102[3:12] | A -");
}

TEST(RefBookReplace, TheOldReferenceCanBeUsedAgainAfterTheReplace) {
    ReferenceBook book;
    book.add(add_msg(1, 1, Side::Buy, 10, 100));
    book.replace(replace_msg(1, 1, 2, 10, 100));
    EXPECT_EQ(book.add(add_msg(1, 1, Side::Sell, 7, 300)), BookError::None);
    EXPECT_EQ(dump(book), "B 100[2:10] | A 300[1:7]");
}

TEST(RefBookReplace, ErrorsChangeNothingAndKeepTheOldOrder) {
    ReferenceBook book;
    book.add(add_msg(1, 1, Side::Buy, 10, 100));
    book.add(add_msg(1, 2, Side::Sell, 20, 105));
    const std::string before = "B 100[1:10] | A 105[2:20]";
    ASSERT_EQ(dump(book), before);

    EXPECT_EQ(book.replace(replace_msg(1, 99, 3, 10, 100)), BookError::UnknownReference);
    EXPECT_EQ(dump(book), before);

    EXPECT_EQ(book.replace(replace_msg(2, 1, 3, 10, 100)), BookError::LocateMismatch);
    EXPECT_EQ(dump(book), before);

    // The new reference is already used by another live order.
    EXPECT_EQ(book.replace(replace_msg(1, 1, 2, 10, 100)), BookError::DuplicateReference);
    EXPECT_EQ(dump(book), before);

    // The new reference equals the old one, which is still live at check time.
    EXPECT_EQ(book.replace(replace_msg(1, 1, 1, 10, 100)), BookError::DuplicateReference);
    EXPECT_EQ(dump(book), before);

    // Zero shares: the old order must survive, not be deleted first.
    EXPECT_EQ(book.replace(replace_msg(1, 1, 3, 0, 100)), BookError::ZeroShares);
    EXPECT_EQ(dump(book), before);
    EXPECT_EQ(book.live_orders(), 2u);
}

TEST(RefBookReplace, ReferenceProblemsComeBeforeShareProblems) {
    ReferenceBook book;
    book.add(add_msg(1, 1, Side::Buy, 10, 100));
    // Unknown old reference and zero shares: unknown wins.
    EXPECT_EQ(book.replace(replace_msg(1, 99, 3, 0, 100)), BookError::UnknownReference);
    // Wrong locate and duplicate new reference: the duplicate is a reference
    // problem, so it is reported first.
    EXPECT_EQ(book.replace(replace_msg(2, 1, 1, 10, 100)), BookError::DuplicateReference);
    // Wrong locate and zero shares: the locate problem comes first.
    EXPECT_EQ(book.replace(replace_msg(2, 1, 3, 0, 100)), BookError::LocateMismatch);
    // Duplicate new reference and zero shares: duplicate wins.
    EXPECT_EQ(book.replace(replace_msg(1, 1, 1, 0, 100)), BookError::DuplicateReference);
}

// ================================================================================
// A short day, worked out by hand
// ================================================================================

TEST(RefBookSequence, ShortDayEndsInTheHandComputedState) {
    ReferenceBook book;
    book.add(add_msg(1, 1, Side::Buy, 100, 50));    // bids 50: [1:100]
    book.add(add_msg(1, 2, Side::Buy, 200, 50));    // bids 50: [1:100, 2:200]
    book.add(add_msg(1, 3, Side::Buy, 50, 49));     // bids 49: [3:50]
    book.add(add_msg(1, 4, Side::Sell, 100, 52));   // asks 52: [4:100]
    book.add(add_msg(1, 5, Side::Sell, 100, 52));   // asks 52: [4:100, 5:100]
    EXPECT_EQ(dump(book), "B 50[1:100,2:200] 49[3:50] | A 52[4:100,5:100]");

    book.execute(exec_msg(1, 1, 40));                       // ref 1 now 60
    book.replace(replace_msg(1, 2, 6, 150, 51));            // ref 2 gone, ref 6 at 51
    book.cancel(cancel_msg(1, 5, 30));                      // ref 5 now 70
    book.remove(delete_msg(1, 3));                          // level 49 disappears
    book.execute_with_price(exec_price_msg(1, 4, 100, 99, true));  // ref 4 gone

    EXPECT_EQ(dump(book), "B 51[6:150] 50[1:60] | A 52[5:70]");
    EXPECT_EQ(book.live_orders(), 3u);
}

// ================================================================================
// Handler adapter and statistics
// ================================================================================

TEST(RefBookStats, AdapterCountsAppliedMessagesAndEachKindOfError) {
    ReferenceBook book;
    book.on_system_event(itch::SystemEvent{});      // ignored
    book.on_stock_directory(itch::StockDirectory{});  // ignored

    book.on_add_order(add_msg(1, 1, Side::Buy, 100, 100));          // applied
    book.on_add_order(add_msg(1, 1, Side::Buy, 100, 100));          // duplicate
    book.on_order_executed(exec_msg(1, 99, 5));                     // unknown
    book.on_order_cancel(cancel_msg(1, 1, 101));                    // too many
    book.on_order_delete(delete_msg(2, 1));                         // locate mismatch
    book.on_order_replace(replace_msg(1, 98, 3, 5, 100));           // unknown
    book.on_order_executed_with_price(exec_price_msg(1, 1, 0, 100, true));  // zero shares

    const itch::BookStats& stats = book.stats();
    EXPECT_EQ(stats.applied, 1u);
    EXPECT_EQ(stats.errors[static_cast<std::size_t>(BookError::DuplicateReference)], 1u);
    EXPECT_EQ(stats.errors[static_cast<std::size_t>(BookError::UnknownReference)], 2u);
    EXPECT_EQ(stats.errors[static_cast<std::size_t>(BookError::TooManyShares)], 1u);
    EXPECT_EQ(stats.errors[static_cast<std::size_t>(BookError::LocateMismatch)], 1u);
    EXPECT_EQ(stats.errors[static_cast<std::size_t>(BookError::ZeroShares)], 1u);
    EXPECT_EQ(stats.total_errors(), 6u);
    EXPECT_EQ(dump(book), "B 100[1:100] | A -");  // only the first add changed anything
}

TEST(RefBookStats, LockedAndCrossedBooksAreCountedAfterEachUpdate) {
    ReferenceBook book;
    book.on_add_order(add_msg(1, 1, Side::Buy, 10, 100));   // no ask yet
    book.on_add_order(add_msg(1, 2, Side::Sell, 10, 101));  // bid 100 < ask 101
    EXPECT_EQ(book.stats().locked_after_update, 0u);
    EXPECT_EQ(book.stats().crossed_after_update, 0u);

    book.on_add_order(add_msg(1, 3, Side::Sell, 10, 100));  // bid 100 == ask 100: locked
    EXPECT_EQ(book.stats().locked_after_update, 1u);
    EXPECT_EQ(book.stats().crossed_after_update, 0u);

    book.on_add_order(add_msg(1, 4, Side::Buy, 10, 102));   // bid 102 > ask 100: crossed
    EXPECT_EQ(book.stats().locked_after_update, 1u);
    EXPECT_EQ(book.stats().crossed_after_update, 1u);

    book.on_order_delete(delete_msg(1, 4));                 // back to bid 100 == ask 100
    EXPECT_EQ(book.stats().locked_after_update, 2u);
    EXPECT_EQ(book.stats().crossed_after_update, 1u);

    book.on_add_order(add_msg(2, 5, Side::Buy, 10, 100));   // other symbol, one sided
    book.on_add_order(add_msg(1, 3, Side::Sell, 10, 100));  // duplicate: error, not counted
    EXPECT_EQ(book.stats().locked_after_update, 2u);
    EXPECT_EQ(book.stats().crossed_after_update, 1u);
    EXPECT_EQ(book.stats().applied, 6u);
    EXPECT_EQ(book.stats().total_errors(), 1u);
}

TEST(RefBookStats, EveryErrorKindHasReadableText) {
    for (std::size_t i = 0; i < itch::kBookErrorKinds; i++) {
        const char* text = itch::book_error_text(static_cast<BookError>(i));
        EXPECT_STRNE(text, "invalid error value") << "kind " << i;
    }
}
