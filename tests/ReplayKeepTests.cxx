// A battle with no won round is not kept as a replay (core/ReplayFile.hxx's
// WorthKeeping and CloseRecording, used by MatchRecording::Finish).

#include <doctest/doctest.h>

#include "core/ReplayFile.hxx"

#include <optional>

using sfve::replay::CloseRecording;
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

TEST_CASE("a battle is kept when its game in progress had won rounds")
{
	SUBCASE("0-0 abandoned is dropped")
	{
		Header header;
		CHECK_FALSE(CloseRecording(header, Game{}));
		REQUIRE(header.games.size() == 1);
		CHECK_FALSE(header.games[0].decided);
		CHECK(header.games[0].wins[0] == 0);
		CHECK(header.games[0].wins[1] == 0);
	}
	SUBCASE("1-0 abandoned is kept")
	{
		Game game;
		game.wins[0] = 1;
		game.endFrame = 1234;
		Header header;
		CHECK(CloseRecording(header, game));
		REQUIRE(header.games.size() == 1);
		CHECK(header.games[0].wins[0] == 1);
		CHECK(header.games[0].wins[1] == 0);
		CHECK(header.games[0].endFrame == 1234);
		CHECK_FALSE(header.games[0].decided);
	}
	SUBCASE("1-1 abandoned is kept")
	{
		Game game;
		game.wins[1] = 1;
		game.wins[0] = 1;
		Header header;
		CHECK(CloseRecording(header, game));
		REQUIRE(header.games.size() == 1);
		CHECK(header.games[0].wins[0] == 1);
		CHECK(header.games[0].wins[1] == 1);
	}
	SUBCASE("a decided game then a 0-0 second game is kept")
	{
		Game decided;
		decided.decided = true;
		decided.winner = 0;
		decided.wins[0] = 2;
		decided.rounds = 2;
		decided.bestOf = 3;
		decided.endFrame = 500;
		Header header;
		header.games.push_back(decided);
		Game second;
		second.endFrame = 600;
		CHECK(CloseRecording(header, second));
		REQUIRE(header.games.size() == 2);
		CHECK(header.games[0].decided);
		CHECK_FALSE(header.games[1].decided);
		CHECK(header.games[1].endFrame == 600);
	}
	SUBCASE("an unreadable game in progress is kept")
	{
		Header header;
		CHECK(CloseRecording(header, std::nullopt));
		CHECK(header.games.empty());
	}
	SUBCASE("the game whose end was already noted is not added again")
	{
		Game decided;
		decided.decided = true;
		decided.winner = 1;
		decided.wins[0] = 1;
		decided.wins[1] = 2;
		decided.rounds = 3;
		decided.bestOf = 3;
		decided.endFrame = 900;
		Header header;
		header.games.push_back(decided);
		Game readAgain = decided;
		readAgain.endFrame = 950;
		CHECK(CloseRecording(header, readAgain));
		REQUIRE(header.games.size() == 1);
		CHECK(header.games[0].endFrame == 900);
	}
	SUBCASE("a decided game read only as the battle closes is kept and added")
	{
		Game decided;
		decided.decided = true;
		decided.winner = 0;
		decided.wins[0] = 2;
		decided.rounds = 2;
		decided.bestOf = 3;
		Header header;
		CHECK(CloseRecording(header, decided));
		REQUIRE(header.games.size() == 1);
		CHECK(header.games[0].decided);
		CHECK(header.games[0].wins[0] == 2);
	}
}
