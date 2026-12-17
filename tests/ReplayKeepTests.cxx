// A battle with no won round is not kept as a replay (core/ReplayFile.hxx's
// WorthKeeping, used by MatchRecording::Finish).

#include <doctest/doctest.h>

#include "core/ReplayFile.hxx"

using sfve::replay::Game;
using sfve::replay::Header;
using sfve::replay::WorthKeeping;

TEST_CASE("a battle is worth keeping only when a game was decided or a round was won")
{
	SUBCASE("no games")
	{
		CHECK_FALSE(WorthKeeping(Header{}));
	}
	SUBCASE("one undecided game at 0-0")
	{
		Header header;
		header.games.push_back(Game{});
		CHECK_FALSE(WorthKeeping(header));
	}
	SUBCASE("a game not yet decided, with a round won by P1")
	{
		Header header;
		Game game;
		game.wins[0] = 1;
		header.games.push_back(game);
		CHECK(WorthKeeping(header));
	}
	SUBCASE("a game not yet decided, with a round won by P2")
	{
		Header header;
		Game game;
		game.wins[1] = 1;
		header.games.push_back(game);
		CHECK(WorthKeeping(header));
	}
	SUBCASE("a decided game")
	{
		Header header;
		Game game;
		game.decided = true;
		game.winner = 1;
		game.wins[1] = 2;
		header.games.push_back(game);
		CHECK(WorthKeeping(header));
	}
	SUBCASE("a decided game whose round read failed")
	{
		Header header;
		Game game;
		game.decided = true;
		header.games.push_back(game);
		CHECK(WorthKeeping(header));
	}
	SUBCASE("a decided game after an undecided one")
	{
		Header header;
		header.games.push_back(Game{});
		Game game;
		game.decided = true;
		header.games.push_back(game);
		CHECK(WorthKeeping(header));
	}
	SUBCASE("a game with a won round after an undecided 0-0 game")
	{
		Header header;
		header.games.push_back(Game{});
		Game game;
		game.wins[0] = 1;
		header.games.push_back(game);
		CHECK(WorthKeeping(header));
	}
}
