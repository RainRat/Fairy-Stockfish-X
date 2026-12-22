/*
  Stockfish, a UCI chess playing engine derived from Glaurung 2.1
  Copyright (C) 2004-2022 The Stockfish developers (see AUTHORS file)

  Stockfish is free software: you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation, either version 3 of the License, or
  (at your option) any later version.

  Stockfish is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
  GNU General Public License for more details.

  You should have received a copy of the GNU General Public License
  along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/

#include <cassert>

#include <algorithm> // For std::count
#include <unordered_map>
#include "movegen.h"
#include "partner.h"
#include "search.h"
#include "thread.h"
#include "uci.h"
#include "syzygy/tbprobe.h"
#include "tt.h"
#include "xboard.h"

namespace Stockfish {

ThreadPool Threads; // Global object

namespace {

StateListPtr copy_state_list_with_relinked_history(const StateListPtr& states) {
  auto snapshot = std::make_unique<std::deque<StateInfo>>(*states);
  std::unordered_map<const StateInfo*, StateInfo*> copiedStates;

  auto original = states->begin();
  auto copied = snapshot->begin();
  for (; original != states->end(); ++original, ++copied)
      copiedStates.emplace(&*original, &*copied);

  original = states->begin();
  copied = snapshot->begin();
  for (; original != states->end(); ++original, ++copied)
  {
      const auto previous = copiedStates.find(original->previous);
      copied->previous = previous == copiedStates.end() ? nullptr : previous->second;
  }

  return snapshot;
}

} // namespace





/// Thread constructor launches the thread and waits until it goes to sleep
/// in idle_loop(). Note that 'searching' and 'exit' should be already set.

Thread::Thread(size_t n) : idx(n), stdThread(&Thread::idle_loop, this) {

  wait_for_search_finished();
}


/// Thread destructor wakes up the thread in idle_loop() and waits
/// for its termination. Thread should be already waiting.

Thread::~Thread() {

  assert(!is_searching());

  exit = true;
  start_searching();
  stdThread.join();
}


/// Thread::clear() reset histories, usually before a new game

void Thread::clear() {

  counterMoves.fill(MOVE_NONE);
  mainHistory.fill(0);
  gateHistory.fill(0);
  lowPlyHistory.fill(0);
  captureHistory.fill(0);

  for (bool inCheck : { false, true })
      for (StatsType c : { NoCaptures, Captures })
      {
          for (auto& to : continuationHistory[inCheck][c])
                for (auto& h : to)
                      h->fill(0);
          continuationHistory[inCheck][c][NO_PIECE][0]->fill(Search::CounterMovePruneThreshold - 1);
      }
}


/// Thread::refresh_eval_tables() drops the pawn and material caches when the
/// variant changes. Their keys are built from piece placement/counts only, so
/// two variants can produce the same key while evaluating it with different
/// board geometry or rules (rank/edge handling, hand scaling, density).

void Thread::refresh_eval_tables(const Variant* v) {

  if (evalTableVariant == v)
      return;

  pawnsTable.clear();
  materialTable.clear();
  evalTableVariant = v;
}


/// Thread::start_searching() wakes up the thread that will start the search

void Thread::start_searching() {

  std::lock_guard<std::mutex> lk(mutex);
  searching = true;
  cv.notify_one(); // Wake up the thread in idle_loop()
}


/// Thread::wait_for_search_finished() blocks on the condition variable
/// until the thread has finished searching.

void Thread::wait_for_search_finished() {

  std::unique_lock<std::mutex> lk(mutex);
  cv.wait(lk, [&]{ return !is_searching(); });
}


/// Thread::idle_loop() is where the thread is parked, blocked on the
/// condition variable, when it has no work to do.

void Thread::idle_loop() {

  // If OS already scheduled us on a different group than 0 then don't overwrite
  // the choice, eventually we are one of many one-threaded processes running on
  // some Windows NUMA hardware, for instance in fishtest. To make it simple,
  // just check if running threads are below a threshold, in this case all this
  // NUMA machinery is not needed.
  if (Options["Threads"] > 8)
      WinProcGroup::bindThisThread(idx);

  while (true)
  {
      std::unique_lock<std::mutex> lk(mutex);
      searching = false;
      cv.notify_one(); // Wake up anyone waiting for search finished
      // Start ponder search from separate thread to prevent deadlock.
      // MainThread::search() raises Threads.stop at the end of every search, so
      // cancellation is tracked via StateMachine::ponderCancel / shuttingDown
      // inside launch_ponder_worker() rather than !Threads.stop here.
      if (Threads.size() && this == Threads.main() && XBoard::stateMachine && XBoard::stateMachine->ponderMove.load())
      {
          lk.unlock();
          XBoard::stateMachine->launch_ponder_worker();
          lk.lock();
      }
      cv.wait(lk, [&]{ return is_searching(); });

      if (exit)
          return;

      lk.unlock();

      search();
  }
}

/// ThreadPool::set() creates/destroys threads to match the requested number.
/// Created and launched threads will immediately go to sleep in idle_loop.
/// Upon resizing, threads are recreated to allow for binding if necessary.

void ThreadPool::set(size_t requested) {

  if (size() > 0)   // destroy any existing thread(s)
  {
      main()->wait_for_search_finished();

      while (size() > 0)
          delete back(), pop_back();
  }

  if (requested > 0)   // create new thread(s)
  {
      push_back(new MainThread(0));

      while (size() < requested)
          push_back(new Thread(size()));
      clear();

      // Reallocate the hash with the new threadpool size
      TT.resize(size_t(Options["Hash"]));

      // Init thread number dependent search params.
      Search::init();
  }
}


/// ThreadPool::invalidate_accumulators() forgets every cached NNUE
/// accumulator. Accumulators are only valid for the network and feature layout
/// that produced them, and they survive in three places: the shared setup
/// chain, the caller's own state list (UCI/XBoard positions), and each
/// thread's root state, which start_thinking() copies from the setup chain.
/// Search rebuilds whatever it needs, so clearing the flags is enough.

void ThreadPool::invalidate_accumulators() {

  auto clear = [](std::deque<StateInfo>& states) {
      for (StateInfo& st : states)
          st.accumulator.computed[WHITE] = st.accumulator.computed[BLACK] = false;
  };

  if (setupStates)
      clear(*setupStates);
  if (setupStateOwner && *setupStateOwner)
  {
      if (setupStateOwner->get() != setupStateSource)
          setupStateSource = nullptr;
      clear(**setupStateOwner);
  }
  else
      setupStateSource = nullptr;

  for (Thread* th : *this)
      th->rootState.accumulator.computed[WHITE] = th->rootState.accumulator.computed[BLACK] = false;
}


/// ThreadPool::clear() sets threadPool data to initial values

void ThreadPool::clear() {

  if (empty())
      return;

  for (Thread* th : *this)
      th->clear();

  main()->callsCnt = 0;
  main()->bestPreviousScore = VALUE_INFINITE;
  main()->previousTimeReduction = 1.0;
}


/// ThreadPool::start_thinking() wakes up main thread waiting in idle_loop() and
/// returns immediately. Main thread will wake up other threads and start the search.

void ThreadPool::start_thinking(Position& pos, StateListPtr& states,
                                const Search::LimitsType& limits, bool ponderMode) {

  main()->wait_for_search_finished();

  main()->stopOnPonderhit = stop = abort = false;
  increaseDepth = true;
  main()->ponder = ponderMode;
  Search::Limits = limits;
  Search::RootMoves rootMoves;

  const bool filterLaserRotations = limits.perft == 0;
  pos.set_search_laser_rotation_filter(filterLaserRotations);
  for (const auto& m : MoveList<LEGAL>(pos))
      if (   (limits.searchmoves.empty() || std::count(limits.searchmoves.begin(), limits.searchmoves.end(), m))
          && (limits.banmoves.empty() || !std::count(limits.banmoves.begin(), limits.banmoves.end(), m)))
          rootMoves.emplace_back(m);
  pos.set_search_laser_rotation_filter(false);

  // Add virtual drops
  if (pos.two_boards() && pos.virtual_drops() && Partner.opptime && limits.time[pos.side_to_move()] > Partner.opptime + 1000)
  {
      if (pos.evasion_checkers())
      {
          MoveList<EVASION_CANDIDATES> evasions(pos);
          for (const auto& evasion : evasions)
              if (pos.virtual_drop(evasion) && pos.legal(evasion))
                  rootMoves.emplace_back(evasion);
      }
      else
      {
          for (const auto& m : MoveList<QUIETS>(pos))
              if (pos.virtual_drop(m) && pos.legal(m))
                  rootMoves.emplace_back(m);
      }
  }

  if (!rootMoves.empty())
      Tablebases::rank_root_moves(pos, rootMoves);

  // Search code assumes a root move entry exists even for terminal positions.
  if (rootMoves.empty())
      rootMoves.emplace_back(MOVE_NONE);

  const std::string rootFen = pos.fen();

  // XBoard takes this state chain back after search so it can continue making
  // and unmaking moves. UCI callers may issue repeated `go` commands for the
  // same position, so retain their chain and give search a read-only snapshot.
  if (CurrentProtocol == XBOARD)
  {
      setupStates = std::move(states);
      setupStateOwner = nullptr;
      setupStateSource = nullptr;
  }
  else if (states.get())
  {
      const bool reusable = setupStates
                         && setupStateOwner == &states
                         && setupStateSource == states.get()
                         && setupStateSize == states->size()
                         && setupStateKey == states->back().key;
      if (!reusable)
      {
          setupStates = copy_state_list_with_relinked_history(states);
          setupStateOwner = &states;
          setupStateSource = states.get();
          setupStateSize = states->size();
          setupStateKey = states->back().key;
      }
  }
  else
  {
      setupStates.reset();
      setupStateOwner = nullptr;
      setupStateSource = nullptr;
  }

  // We use Position::set() to set root position across threads. But there are
  // some StateInfo fields (previous, pliesFromNull, capturedPiece) that cannot
  // be deduced from a fen string, so set() clears them and they are set from
  // setupStates->back() later. The rootState is per thread, earlier states are shared
  // since they are read-only.
  for (Thread* th : *this)
  {
      th->nodes = th->tbHits = th->nmpMinPly = th->bestMoveChanges = 0;
      th->rootDepth = th->completedDepth = 0;
      th->rootMoves = rootMoves;
      th->rootPos.set(pos.variant(), rootFen, pos.is_chess960(), &th->rootState, th);
      th->rootPos.set_search_laser_rotation_filter(filterLaserRotations);
      if (setupStates && !setupStates->empty())
          th->rootState = setupStates->back();
  }

  main()->start_searching();
}

Thread* ThreadPool::get_best_thread() const {

    Thread* bestThread = front();
    if (bestThread->rootMoves.empty())
        return bestThread;

    std::map<Move, int64_t> votes;
    Value minScore = VALUE_NONE; // Seed with maximum value (VALUE_NONE is larger than any valid score)
    auto incomplete_iteration = [](const Thread* th) {
        return th->completedDepth != th->rootDepth;
    };

    // Find minimum score of all threads
    for (Thread* th: *this)
    {
        if (th->rootMoves.empty())
            continue;
        minScore = std::min(minScore, th->rootMoves[0].score);
    }

    // Vote according to score and depth, and select the best thread
    for (Thread* th : *this)
    {
        if (th->rootMoves.empty())
            continue;
        votes[th->rootMoves[0].pv[0]] +=
            (th->rootMoves[0].score - minScore + 14) * int(th->completedDepth);

        const auto bestThreadScore = bestThread->rootMoves[0].score;
        const auto newThreadScore  = th->rootMoves[0].score;

        const bool bestThreadInProvenWin  = bestThreadScore >= VALUE_TB_WIN_IN_MAX_PLY
                                         && !incomplete_iteration(bestThread);
        const bool newThreadInProvenWin   = newThreadScore >= VALUE_TB_WIN_IN_MAX_PLY
                                         && !incomplete_iteration(th);
        const bool bestThreadInProvenLoss = bestThreadScore != -VALUE_INFINITE
                                         && bestThreadScore <= VALUE_TB_LOSS_IN_MAX_PLY
                                         && !incomplete_iteration(bestThread);
        const bool newThreadInProvenLoss  = newThreadScore != -VALUE_INFINITE
                                         && newThreadScore <= VALUE_TB_LOSS_IN_MAX_PLY
                                         && !incomplete_iteration(th);

        if (bestThreadInProvenWin)
        {
            // Make sure we pick the shortest mate / TB conversion
            if (newThreadInProvenWin && newThreadScore > bestThreadScore)
                bestThread = th;
        }
        else if (bestThreadInProvenLoss)
        {
            // A proven win must always escape a proven loss. Among losses keep
            // the shortest mated / TB conversion, matching Stockfish 19's
            // fastest-proof voting rather than the older upstream-master rule
            // that stalled mate for as long as possible.
            if (newThreadInProvenWin)
                bestThread = th;
            else if (newThreadInProvenLoss && newThreadScore < bestThreadScore)
                bestThread = th;
        }
        // Completed decisive proofs (win or loss) override non-decisive
        // results, matching Stockfish 19 thread selection.
        else if (   newThreadInProvenWin
                 || newThreadInProvenLoss
                 || (   newThreadScore > VALUE_TB_LOSS_IN_MAX_PLY
                     && votes[th->rootMoves[0].pv[0]] > votes[bestThread->rootMoves[0].pv[0]]))
            bestThread = th;
    }

    return bestThread;
}


/// Start non-main threads

void ThreadPool::start_searching() {

    for (Thread* th : *this)
        if (th != front())
            th->start_searching();
}


/// Wait for non-main threads

void ThreadPool::wait_for_search_finished() const {

    for (Thread* th : *this)
        if (th != front())
            th->wait_for_search_finished();
}

} // namespace Stockfish
