// A battle with no won round is not kept as a replay (core/ReplayFile.hxx's
// WorthKeeping, used by MatchRecording::Finish).

#include <doctest/doctest.h>

#include "core/ReplayFile.hxx"

#include <optional>

using sfve::replay::Game;
using sfve::replay::Header;
using sfve::replay::WorthKeeping;

namespace {

Game Won(int p1, int p2)
{
	Game game;
	game.wins[0] = p1;
	game.wins[1] = p2;
	return game;
}

Game Decided(int winner)
{
	Game game;
	game.decided = true;
	game.winner = winner;
	return game;
}

} // namespace

TEST_CASE("a battle is kept only when a game was decided or a round was won")
{
	const Game zeroZero{};
	SUBCASE("left at 0-0 with no game noted: dropped")
	{
		CHECK_FALSE(WorthKeeping(Header{}, zeroZero));
	}
	SUBCASE("left at 1-0 or 0-1 in the game in progress: kept")
	{
		CHECK(WorthKeeping(Header{}, Won(1, 0)));
		CHECK(WorthKeeping(Header{}, Won(0, 1)));
	}
	SUBCASE("left at 1-1 in the game in progress: kept")
	{
		CHECK(WorthKeeping(Header{}, Won(1, 1)));
	}
	SUBCASE("a decided game, then the next left at 0-0: kept")
	{
		Header header;
		header.games.push_back(Decided(0));
		CHECK(WorthKeeping(header, zeroZero));
	}
	SUBCASE("a decided game whose round read failed: kept")
	{
		Header header;
		header.games.push_back(Decided(1));
		CHECK(WorthKeeping(header, zeroZero));
	}
	SUBCASE("a game decided as the battle closed, read only then: kept")
	{
		CHECK(WorthKeeping(Header{}, Decided(0)));
	}
	SUBCASE("match data that could not be read: kept")
	{
		CHECK(WorthKeeping(Header{}, std::nullopt));
	}
	SUBCASE("the header is left as the games' ends noted it")
	{
		Header header;
		header.games.push_back(Decided(0));
		CHECK(WorthKeeping(header, Won(1, 1)));
		CHECK(header.games.size() == 1);
	}
}
