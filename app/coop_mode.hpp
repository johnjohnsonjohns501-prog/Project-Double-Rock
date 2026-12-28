#pragma once

#include "double_rock/coop_session.hpp"
#include "double_rock/native_runtime.hpp"
#include "double_rock/party.hpp"
#include "net_worker.hpp"
#include "online.hpp"
#include "uds_transport.hpp"

#include <algorithm>
#include <atomic>

namespace double_rock::app {

enum class CoopChoice : std::uint8_t { One, Shared, Host, Join, OnlineHost, OnlineJoin };

// Joins the game's steps (runtime/native) to the link (runtime/net) and the wireless.
class CoopMode final : public runtime::CoopPartner {
public:
    CoopChoice choice{CoopChoice::One};
    std::uint8_t character{runtime::MegaCoop::kLikeFirst}; // of player 2
    UdsTransport wireless; // the 3DS's own, to a console nearby
    Online online;         // one Wi-Fi network, or the world
    // Both players, from the moment they find each other until one leaves: games begin and
    // end inside it.
    net::Party party;

    bool two_consoles() const noexcept
    {
        return choice != CoopChoice::One && choice != CoopChoice::Shared;
    }
    bool is_online() const noexcept
    {
        return choice == CoopChoice::OnlineHost || choice == CoopChoice::OnlineJoin;
    }
    bool host() const noexcept
    {
        return choice == CoopChoice::Host || choice == CoopChoice::OnlineHost;
    }
    bool open() const noexcept { return is_online() ? online.line.open() : wireless.open(); }
    void Close() noexcept
    {
        party.Close(Now());
        worker_.Stop();
        wireless.Close();
        online.Close();
    }
    // The other console has just been found.
    void Together() noexcept
    {
        way_.mode = this;
        party.Open(way_, host(), Now());
    }
    // Between games, once a picture.
    void Lobby() noexcept
    {
        const std::uint32_t now = Now();
        party.Poll(now);
        if (is_online()) online.line.Poll(now);
    }
    bool PartyGone() const noexcept { return !open() || party.Gone(Now()); }
    // While the game runs. Whoever leaves ends it for both. When the connection breaks,
    // player 1 may finish the stage alone; player 2 has nothing left to follow, and nobody
    // waits at the start of a stage for a console that is gone.
    bool GameOver() const noexcept
    {
        if (!two_consoles() || !party.open()) return false;
        return party.OtherEnded() || ((!host() || (waiting() && !playing())) && PartyGone());
    }
    // Before the game runs, and when it has ended.
    void Begin(runtime::NativeRuntimeSession& game) noexcept
    {
        game.EnableCoop(choice != CoopChoice::One);
        game.ChooseCoopCharacter(character);
        // A game that is resumed after leaving it has no connection any more: it goes on
        // alone instead of waiting for nobody at the next stage.
        const bool linked = two_consoles() && open();
        game.SetCoopPartner(linked ? this : nullptr);
        if (!linked) return;
        if (is_online()) worker_.Start(online.line);
        else worker_.Start(wireless);
        session_.Connect(&party, host());
        SetDelay();
    }
    void End(runtime::NativeRuntimeSession& game) noexcept
    {
        game.EnableCoop(false);
        game.SetCoopPartner(nullptr);
        session_.Disconnect(); // the party goes on
        party.EndGame(Now());
        worker_.Stop();
        waiting_ = false;
    }

    std::uint32_t own_player() const noexcept override { return host() ? 0u : 1u; }

    bool BeginStage(std::uint32_t stage, std::uint32_t (&seeds)[2]) noexcept override
    {
        net::CoopSession::Seeds both{seeds[0], seeds[1]};
        const bool go = session_.BeginStage(stage, both, Now());
        own_stage_.store(stage, std::memory_order_relaxed);
        other_stage_.store(session_.other_stage(), std::memory_order_relaxed);
        seeds[0] = both[0];
        seeds[1] = both[1];
        return Waited(go);
    }
    bool Step(std::uint16_t own, std::uint32_t check, std::uint16_t (&both)[2]) noexcept override
    {
        net::CoopLink::Buttons buttons;
        const bool go = session_.Step(own, check, buttons, Now());
        if (go && session_.playing()) {
            // How long a step takes here, waiting for the other side included.
            const std::uint32_t now = Now(), took = now - stepped_;
            if (took < 200u) step_ms8_ += took - step_ms8_ / 8u;
            stepped_ = now;
        }
        if (go && session_.playing()) both[0] = buttons.player[0], both[1] = buttons.player[1];
        return Waited(go);
    }
    bool playing() const noexcept override { return session_.playing(); }
    bool linked() const noexcept override { return open(); }
    void LeaveStage() noexcept override { session_.LeaveStage(Now()); }
    void GiveProgress(const std::uint8_t* data, std::size_t size) noexcept override
    {
        session_.GiveProgress(data, size);
    }
    std::size_t TakeProgress(std::uint8_t* data, std::size_t capacity) noexcept override
    {
        return session_.TakeProgress(data, capacity, Now());
    }
    // The game's thread, often. Between stages nobody else sends anything: without this a
    // router forgets the way, and a player who lost the connection could not come back.
    void KeepAlive() noexcept
    {
        if (!two_consoles() || !open()) return;
        const std::uint32_t now = Now();
        if (now - listened_ < 4u) return;
        listened_ = now;
        party.Tell(now);
        if (session_.playing() || waiting()) return; // the stage takes what comes
        session_.Listen(now); // has the other player picked a stage?
        other_stage_.store(session_.other_stage(), std::memory_order_relaxed);
        if (!is_online() || now - kept_ < 100u) return;
        kept_ = now;
        online.line.Poll(now, false);
        SetDelay();
    }

    // As MegaCoop makes them: the character of player 1 above 24 bits of the stage. 0: unknown.
    std::uint32_t other_stage() const noexcept { return other_stage_.load(std::memory_order_relaxed); }
    std::uint32_t own_stage() const noexcept { return own_stage_.load(std::memory_order_relaxed); }
    // Time in which this console stood still because the other one's buttons were not there.
    std::uint64_t waited_ticks() const noexcept { return waited_ticks_; }
    bool waiting() const noexcept { return waiting_.load(std::memory_order_relaxed); }
    const net::CoopSession& session() const noexcept { return session_; }

private:
    // For the next stage: the host's number counts for both.
    void SetDelay() noexcept
    {
        if (is_online())
            session_.SetDelay(online.line.Delay(std::clamp<std::uint32_t>(step_ms8_ / 8u, 16u, 45u)));
    }
    static std::uint32_t Now() noexcept { return static_cast<std::uint32_t>(osGetTime()); }
    bool Waited(bool go) noexcept
    {
        const bool before = waiting_.exchange(!go, std::memory_order_relaxed);
        const std::uint64_t now = svcGetSystemTick();
        if (before) waited_ticks_ += now - waited_from_;
        waited_from_ = now;
        if (!go) svcSleepThread(200000ll); // the wireless needs the time more
        return go;
    }

    // To the other console: with the network's own thread while a game runs.
    struct Way final : net::Transport {
        CoopMode* mode{};
        net::Transport& To() const noexcept
        {
            if (mode->is_online()) return mode->online.line;
            if (mode->worker_.running()) return mode->worker_;
            return mode->wireless;
        }
        bool Send(const std::uint8_t* data, std::size_t size) noexcept override { return To().Send(data, size); }
        std::size_t Receive(std::uint8_t* data, std::size_t capacity) noexcept override
        {
            return To().Receive(data, capacity);
        }
    };
    Way way_;
    net::CoopSession session_;
    std::atomic<std::uint32_t> other_stage_{0u}, own_stage_{0u};
    NetWorker worker_;
    std::uint64_t waited_ticks_{}, waited_from_{};
    std::uint32_t kept_{}, stepped_{}, listened_{};
    std::uint32_t step_ms8_{25u * 8u}; // eight times the mean
    std::atomic<bool> waiting_{false};
};

} // namespace double_rock::app
