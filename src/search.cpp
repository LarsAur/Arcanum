#include <search.hpp>
#include <uci/uci.hpp>
#include <utils.hpp>
#include <syzygy.hpp>
#include <algorithm>
#include <cmath>

using namespace Arcanum;

TUNABLE_PARAM(timeParam1, 2018, 0, 3000)
TUNABLE_PARAM(timeParam2, 1392, 0, 3000)

#define DRAW_VALUE 0

Searcher::Searcher(bool verbose) :
m_tt(TranspositionTable()),
m_pvTable(PvTable(MaxSearchPly)),
m_stats(SearchStats()),
m_verbose(verbose)
{
    m_lmrReductions = new uint8_t[MaxSearchDepth * MaxMoveCount];
    ASSERT_OR_EXIT(m_lmrReductions != nullptr, "Failed to allocate memory for LMR reductions")

    m_initializeTables();
}

Searcher::~Searcher()
{
    delete[] m_lmrReductions;
}

void Searcher::m_initializeTables()
{
    // Initialize the LMR reduction lookup table
    for(uint8_t d = 0; d < MaxSearchDepth; d++)
    {
        for(uint8_t m = 0; m < MaxMoveCount; m++)
        {
            if((d == 0) || (m == 0))
            {
                m_lmrReductions[d * MaxMoveCount + m] = 0;
            }
            else
            {
                m_lmrReductions[d * MaxMoveCount + m] = static_cast<uint8_t>((std::log2(m) * std::log2(d) / 3));
            }
        }
    }

    // Initialize the LMP threshold lookup table
    for(uint8_t d = 0; d < MaxSearchDepth; d++)
    {
        m_lmpThresholds[0][d] = 1.5f + 0.5f * d * d;
        m_lmpThresholds[1][d] = 3.0f + 1.5f * d * d;
        m_staticPruneMargins[0][d] = std::clamp(-25 * d * d, -10000, 0);  // Quiet moves
        m_staticPruneMargins[1][d] = std::clamp(-100 * d, -10000, 0); // Captures
    }
}

inline uint8_t Searcher::m_getReduction(uint8_t depth, uint8_t moveNumber) const
{
    return m_lmrReductions[depth * MaxMoveCount + moveNumber];
}

void Searcher::setVerbose(bool enable)
{
    m_verbose = enable;
}

void Searcher::resizeTT(uint32_t mbSize)
{
    m_tt.resize(mbSize);
}

void Searcher::clear()
{
    m_tt.clear();
    m_heuristics.clear();
}

eval_t Searcher::m_adjustEval(eval_t rawEval, Board& board)
{
    if(board.isChecked() || Evaluator::isMateScore(rawEval) || !board.hasLegalMove())
    {
        return rawEval;
    }

    eval_t adjustedEval = rawEval + m_heuristics.correctionHistory.get(board);
    return Evaluator::clampEval(adjustedEval);
}

template <bool isPv>
eval_t Searcher::m_alphaBetaQuiet(Board& board, eval_t alpha, eval_t beta, uint32_t plyFromRoot)
{
    if(m_shouldStop())
    {
        return 0;
    }

    m_numNodesSearched++;
    m_stats.qSearchNodes++;

    if constexpr (isPv)
    {
        m_pvTable.updatePvLength(plyFromRoot);
        m_seldepth = std::max(m_seldepth, uint8_t(plyFromRoot));
        m_stats.pvNodes++;
    }
    else
    {
        m_stats.nonPvNodes++;
    }

    if(m_isDraw(board, plyFromRoot))
    {
        return DRAW_VALUE;
    }

    eval_t bestScore = -Evaluator::MateScore;

    std::optional<TTEntry> entry = m_tt.get(board.getHash(), plyFromRoot);
    Move ttMove = NULL_MOVE;
    if(entry.has_value())
    {
        PackedMove packedMove = entry->getPackedMove();
        ttMove = board.generateMoveWithInfo(packedMove.from(), packedMove.to(), packedMove.promotionInfo());
    }

    if(!isPv && entry.has_value())
    {
        switch (entry->getTTFlag())
        {
        case TTFlag::EXACT:
            m_stats.exactTTValuesUsed++;
            return entry->eval;
        case TTFlag::LOWER_BOUND:
            if(entry->eval >= beta)
            {
                m_stats.lowerTTValuesUsed++;
                return entry->eval;
            }
            break;
        case TTFlag::UPPER_BOUND:
            if(entry->eval <= alpha)
            {
                m_stats.upperTTValuesUsed++;
                return entry->eval;
            }
        }
    }

    m_heuristics.killerManager.clearPly(plyFromRoot + 1);

    eval_t rawEval;
    if(entry.has_value())
    {
        rawEval = entry->rawEval;
    }
    else
    {
        m_stats.evaluations++;
        rawEval = m_evaluator.evaluate(board, plyFromRoot);
    }

    eval_t staticEval = m_adjustEval(rawEval, board);

    bool isChecked = board.isChecked();

    if(!isChecked)
    {
        if(staticEval >= beta)
        {
            return staticEval;
        }

        if(staticEval > alpha)
        {
            alpha = staticEval;
        }

        bestScore = staticEval;
    }

    // Genereate only capture moves if not in check, else generate all moves
    Move *moves = board.getLegalCaptureMoves();
    uint8_t numMoves = board.getNumLegalMoves();
    if(numMoves == 0)
    {
        return staticEval;
    }

    if(plyFromRoot >= MaxSearchPly - 1)
    {
        return staticEval;
    }

    // Push the board on the search stack
    m_searchStacks.hashes     [plyFromRoot] = board.getHash();
    m_searchStacks.staticEvals[plyFromRoot] = staticEval;
    m_searchStacks.moves      [plyFromRoot] = NULL_MOVE;

    MoveSelector moveSelector = MoveSelector(moves, numMoves, plyFromRoot, &m_heuristics, &board, ttMove, m_searchStacks.moves);
    TTFlag ttFlag = TTFlag::UPPER_BOUND;
    Move bestMove = NULL_MOVE;
    while(const Move *move = moveSelector.getNextMove())
    {
        if(!isChecked && !move->isPromotion() && !board.see(*move))
        {
            m_stats.quietSeeCuts++;
            continue;
        }

        Board newBoard = Board(board);
        newBoard.performMove(*move);
        m_tt.prefetch(newBoard.getHash());
        m_evaluator.pushMoveToAccumulator(board, *move);
        m_searchStacks.moves[plyFromRoot] = *move;
        eval_t score = -m_alphaBetaQuiet<isPv>(newBoard, -beta, -alpha, plyFromRoot + 1);
        m_evaluator.popMoveFromAccumulator();

        // The score is invalid if the search was stopped, avoid polluting heuristics
        if(m_shouldStop())
        {
            return 0;
        }

        if(score > bestScore)
        {
            bestScore = score;
        }

        if(score > alpha)
        {
            bestMove = *move;
            if constexpr(isPv)
            {
                m_pvTable.updatePv(*move, plyFromRoot);
                ttFlag = TTFlag::EXACT;
            }
            alpha = score;
        }

        if(alpha >= beta)
        {
            ttFlag = TTFlag::LOWER_BOUND;
            if(board.isQuiet(*move))
            {
                m_heuristics.killerManager.add(*move, plyFromRoot);
            }
            break;
        }
    }

    if(m_shouldStop())
    {
        return 0;
    }

    m_tt.add(bestScore, bestMove, isPv, 0, plyFromRoot, rawEval, ttFlag, board.getHash());

    return bestScore;
}

template <bool isPv>
eval_t Searcher::m_alphaBeta(Board& board, eval_t alpha, eval_t beta, int depth, uint32_t plyFromRoot, bool cutnode, int32_t totalExtensions, Move skipMove)
{
    if(depth <= 0)
    {
        return m_alphaBetaQuiet<isPv>(board, alpha, beta, plyFromRoot);
    }

    if(m_shouldStop())
    {
        return 0;
    }

    m_numNodesSearched++;
    if constexpr (isPv)
    {
        m_pvTable.updatePvLength(plyFromRoot);
        m_seldepth = std::max(m_seldepth, uint8_t(plyFromRoot));
        m_stats.pvNodes++;
    }
    else
    {
        m_stats.nonPvNodes++;
    }

    if(m_isDraw(board, plyFromRoot))
    {
        return DRAW_VALUE;
    }

    // Mate distance pruning
    alpha = std::max(alpha, eval_t(plyFromRoot - Evaluator::MateScore));
    beta = std::min(beta, eval_t(Evaluator::MateScore - plyFromRoot - 1));
    if (alpha >= beta)
    {
        return alpha;
    }

    eval_t originalAlpha = alpha;
    eval_t bestScore = -Evaluator::MateScore;
    eval_t maxScore = Evaluator::MateScore;

    std::optional<TTEntry> entry = m_tt.get(board.getHash(), plyFromRoot);
    Move ttMove = NULL_MOVE;
    if(entry.has_value())
    {
        PackedMove packedMove = entry->getPackedMove();
        ttMove = board.generateMoveWithInfo(packedMove.from(), packedMove.to(), packedMove.promotionInfo());
    }

    if(!isPv && entry.has_value() && (entry->depth >= depth) && skipMove.isNull())
    {
        switch (entry->getTTFlag())
        {
        case TTFlag::EXACT:
            m_stats.exactTTValuesUsed++;
            return entry->eval;
        case TTFlag::LOWER_BOUND:
            if(entry->eval >= beta)
            {
                m_stats.lowerTTValuesUsed++;
                return entry->eval;
            }
            break;
        case TTFlag::UPPER_BOUND:
            if(entry->eval <= alpha)
            {
                m_stats.upperTTValuesUsed++;
                return entry->eval;
            }
        }
    }

    // Table base probe
    if(skipMove.isNull())
    {
        Syzygy::WDLResult tbResult = Syzygy::TBProbeWDL(board);

        if(tbResult != Syzygy::WDLResult::FAILED)
        {
            m_tbHits++;
            eval_t tbScore;
            TTFlag tbFlag;

            switch (tbResult)
            {
            case Syzygy::WDLResult::WIN:
                tbFlag = TTFlag::LOWER_BOUND;
                tbScore = Evaluator::TbMateScore - plyFromRoot;
                break;
            case Syzygy::WDLResult::LOSS:
                tbFlag = TTFlag::UPPER_BOUND;
                tbScore = -Evaluator::TbMateScore + plyFromRoot;
                break;
            default: // DRAW
                tbFlag = TTFlag::EXACT;
                tbScore = DRAW_VALUE;
            }

            if((tbFlag == TTFlag::EXACT) || (tbFlag == TTFlag::LOWER_BOUND ? tbScore >= beta : tbScore <= alpha))
            {
                // Use a somewhat higher depth for the TB score in the TT,
                // Both to give it priority and to make it useful for following iterations
                uint8_t tbDepth = std::min(uint8_t(depth + 6), uint8_t(MaxSearchDepth));
                eval_t rawEval = m_evaluator.evaluate(board, plyFromRoot);
                m_tt.add(tbScore, NULL_MOVE, isPv, tbDepth, plyFromRoot, rawEval, tbFlag, board.getHash());
                return tbScore;
            }

            if(tbFlag == TTFlag::LOWER_BOUND)
            {
                bestScore = tbScore;
                alpha = std::max(alpha, tbScore);
            }
            else
            {
                maxScore = tbScore;
            }
        }
    }

    m_heuristics.killerManager.clearPly(plyFromRoot + 1);

    Move bestMove = NULL_MOVE;
    Move* moves = nullptr;
    uint8_t numMoves = 0;

    moves = board.getLegalMoves();
    numMoves = board.getNumLegalMoves();

    eval_t rawEval;
    if(entry.has_value())
    {
        rawEval = entry->rawEval;
    }
    else
    {
        m_stats.evaluations++;
        rawEval = m_evaluator.evaluate(board, plyFromRoot);
    }

    eval_t staticEval = m_adjustEval(rawEval, board);

    if(numMoves == 0)
    {
        return staticEval;
    }

    if(plyFromRoot >= MaxSearchPly - 1)
    {
        return staticEval;
    }

    bool isChecked = board.isChecked();
    bool isImproving = (plyFromRoot > 1) && (staticEval > m_searchStacks.staticEvals[plyFromRoot - 2]);
    bool isWorsening = (plyFromRoot > 1) && (staticEval < m_searchStacks.staticEvals[plyFromRoot - 2]);
    Move prevMove = m_searchStacks.moves[plyFromRoot-1];
    bool isNullMoveSearch = prevMove.isNull();

    // Push the board on the search stack
    m_searchStacks.hashes     [plyFromRoot] = board.getHash();
    m_searchStacks.staticEvals[plyFromRoot] = staticEval;
    m_searchStacks.moves      [plyFromRoot] = NULL_MOVE;

    if(!isPv && !isChecked && skipMove.isNull())
    {
        // Reverse futility pruning
        if(!Evaluator::isCloseToMate(board, beta) && depth < 9)
        {
            bool opponentHasEasyCapture = board.hasEasyCapture(Color(board.getTurn()^1));
            eval_t futilityMargin = std::max(50, 100 * depth - 100 * (!opponentHasEasyCapture));
            if(staticEval - futilityMargin >= beta)
            {
                m_stats.reverseFutilityCutoffs++;
                return (staticEval + beta) / 2;
            }
        }

        // Razoring
        if(!Evaluator::isCloseToMate(board, alpha))
        {
            if(staticEval + 200 * depth < alpha)
            {
                Board newBoard = Board(board);
                eval_t razorEval = m_alphaBetaQuiet<false>(newBoard, alpha, beta, plyFromRoot);
                if(razorEval <= alpha)
                {
                    m_stats.razorCutoffs++;
                    return razorEval;
                }
                m_stats.failedRazorCutoffs++;
            }
        }

        // Null move search
        if(depth > 2 && !isNullMoveSearch && staticEval >= beta && !Evaluator::isMateScore(beta) && board.hasOfficers(board.getTurn()))
        {
            Board newBoard = Board(board);
            int R = 4 + isImproving + depth / 4;
            newBoard.performNullMove();
            m_tt.prefetch(newBoard.getHash());
            m_searchStacks.moves[plyFromRoot] = NULL_MOVE;
            eval_t nullMoveScore = -m_alphaBeta<false>(newBoard, -beta, -beta + 1, depth - R, plyFromRoot + 1, !cutnode, totalExtensions);

            if(nullMoveScore >= beta)
            {
                m_stats.nullMoveCutoffs++;
                return Evaluator::isMateScore(nullMoveScore) ? beta : nullMoveScore;
            }
            m_stats.failedNullMoveCutoffs++;
        }

        // ProbCut
        eval_t probBeta = beta + 300;
        if(depth >= 6
        && !Evaluator::isMateScore(beta)
        && (!entry.has_value() || (entry->depth < depth - 3) || entry->eval >= probBeta))
        {
            MoveSelector moveSelector = MoveSelector(moves, numMoves, plyFromRoot, &m_heuristics, &board, ttMove, m_searchStacks.moves);
            moveSelector.skipQuiets(); // Note: Killers and counters are still included
            while(const Move* move = moveSelector.getNextMove())
            {
                if(!board.see(*move, 1))
                {
                    continue;
                }

                Board newBoard = Board(board);
                newBoard.performMove(*move);
                m_tt.prefetch(newBoard.getHash());
                m_evaluator.pushMoveToAccumulator(board, *move);
                m_searchStacks.moves[plyFromRoot] = *move;

                m_stats.probCutQSearches++;
                eval_t score = -m_alphaBetaQuiet<false>(newBoard, -probBeta, -probBeta + 1, plyFromRoot + 1);

                if(score >= probBeta)
                {
                    m_stats.probCutSearches++;
                    score = -m_alphaBeta<false>(newBoard, -probBeta, -probBeta + 1, depth - 4, plyFromRoot + 1, cutnode, totalExtensions);
                }

                m_evaluator.popMoveFromAccumulator();

                if(score >= probBeta)
                {
                    m_stats.probCuts++;
                    return score;
                }
            }
            m_stats.failedProbCuts++;
        }
    }

    MoveSelector moveSelector = MoveSelector(moves, numMoves, plyFromRoot, &m_heuristics, &board, ttMove, m_searchStacks.moves);
    uint8_t quietMovesPerformed = 0;
    uint8_t captureMovesPerformed = 0;
    Move performedMoves[MaxMoveCount];
    uint32_t moveNumber = 0;

    while (const Move* move = moveSelector.getNextMove())
    {
        if(*move == skipMove)
        {
            continue;
        }

        int32_t historyScore = 0;
        if(board.isQuiet(*move))
        {
            historyScore = m_heuristics.quietHistory.get(*move, board.getTurn())
                         + m_heuristics.continuationHistory.get(m_searchStacks.moves, plyFromRoot, *move, board.getTurn());
        }

        if(!isPv
        && board.hasOfficers(board.getTurn())
        && !Evaluator::isLosingScore(bestScore))
        {
            if(!move->isPromotion()
            && !move->isCastle())
            {
                eval_t margin = m_staticPruneMargins[board.isCapture(*move)][depth];
                if(!board.see(*move, margin))
                {
                    m_stats.seePrunedMoves++;
                    continue;
                }
            }

            // Late move pruning (LMP)
            // Skip quiet moves after having tried a certain number of moves
            if(!isChecked
            && !moveSelector.isSkippingQuiets()
            && moveNumber >= m_lmpThresholds[isImproving][depth])
            {
                moveSelector.skipQuiets();

                // Track the number of quiet moves skipped
                m_stats.lmpPrunedMoves += moveSelector.getNumQuietsLeft();
            }

            // Prune quiet positions with low history scores
            // Note that we keep counter moves and killer moves
            // in case they have a low history score
            if( board.isQuiet(*move)
            && (historyScore < -3000 * depth)
            && !m_heuristics.killerManager.contains(*move, plyFromRoot)
            && !m_heuristics.counterManager.contains(*move, prevMove, board.getTurn())
            && (moveNumber != 0))
            {
                moveSelector.skipQuiets();
                // Track the number of quiet moves skipped
                // +1 as this move is skipped as well
                m_stats.historyPrunedMoves += moveSelector.getNumQuietsLeft() + 1;
                continue;
            }

            // Futility pruning
            if(board.isQuiet(*move)
            && moveNumber >= 1
            && depth <= 10
            && !isChecked
            && (staticEval + 150 * (depth + 1) <= alpha))
            {
                m_stats.futilityPrunedMoves += moveSelector.getNumQuietsLeft();
                moveSelector.skipQuiets();
                continue;
            }
        }

        // Generate new board and make the move
        Board newBoard = Board(board);
        newBoard.performMove(*move);
        m_tt.prefetch(newBoard.getHash());
        eval_t score;

        // Extend search when only a single move is available
        int32_t extension = (numMoves == 1);

        // Singular extension
        if(
            skipMove.isNull()
            && extension == 0
            && numMoves > 1
            && depth >= 7
            && entry.has_value()
            && ttMove == *move
            && entry->getTTFlag() != TTFlag::UPPER_BOUND
            && entry->depth >= depth - 2
            && !Evaluator::isMateScore(entry->eval))
        {
            m_stats.singularExtensionAttempts++;

            eval_t seBeta = entry->eval - 3 * (depth / 2);
            uint8_t seDepth = (depth - 1) / 2;
            eval_t seScore = m_alphaBeta<false>(board, seBeta - 1, seBeta, seDepth, plyFromRoot, cutnode, totalExtensions, *move);

            if(!isPv && (seScore < seBeta - 20) && (plyFromRoot < 2 * m_rootDepth))
            {
                extension = 2;
                m_stats.doubleExtensions++;
            }
            else if(seScore < seBeta)
            {
                extension = 1;
                m_stats.singularExtensions++;
            }
            else if(!isPv && seBeta >= beta && !Evaluator::isMateScore(seScore))
            {
                m_stats.singularExtensionCuts++;
                return seBeta;
            }
            else if(seScore >= seBeta && entry->eval > beta)
            {
                extension = -2;
                m_stats.doubleReductions++;
            }
            else if(seScore >= seBeta && cutnode)
            {
                extension = -1;
                m_stats.singularReductions++;
            }
        }

        // Limit the number of extensions
        // Note: For depth Maxdepth-2, +2 extension is ok as the newDepth also subtracts 1
        if((extension > 0)
        && ((totalExtensions > 32) || (depth >= int32_t(MaxSearchDepth) - 1)))
        {
            extension = 0;
        }

        m_evaluator.pushMoveToAccumulator(board, *move);
        m_searchStacks.moves[plyFromRoot] = *move;

        int32_t newDepth = depth + extension - 1;
        int32_t newTotalExtensions = totalExtensions + extension;

        if(moveNumber == 0)
        {
            score = -m_alphaBeta<isPv>(newBoard, -beta, -alpha, newDepth, plyFromRoot + 1, !(isPv | cutnode), newTotalExtensions);
        }
        else
        {
            // Late move reduction (LMR)
            int8_t R = 0;
            if(depth >= 3 && board.isQuiet(*move) && !isChecked && !Evaluator::isMateScore(bestScore) )
            {
                R =  m_getReduction(depth, moveNumber);
                R += isWorsening;
                R -= newBoard.isChecked();
                R -= m_heuristics.killerManager.contains(*move, plyFromRoot);
                R -= m_heuristics.counterManager.contains(*move, prevMove, board.getTurn());
                R -= historyScore / 8000;
                R += cutnode;
                R -= isPv;
                R = std::max(int8_t(0), R);
            }

            int32_t reducedDepth = newDepth - R;

            score = -m_alphaBeta<false>(newBoard, -alpha - 1, -alpha, reducedDepth, plyFromRoot + 1, !cutnode, newTotalExtensions);
            m_stats.researchesRequired += score > alpha && (isPv || newDepth > reducedDepth);
            m_stats.nullWindowSearches += 1;

            // Potential research of LMR returns a score > alpha
            if(score > alpha && newDepth > reducedDepth)
            {
                score = -m_alphaBeta<false>(newBoard, -alpha - 1, -alpha, newDepth, plyFromRoot + 1, !cutnode, newTotalExtensions);
                m_stats.researchesRequired += score > alpha && isPv;
                m_stats.nullWindowSearches += 1;
            }

            if(score > alpha && isPv)
            {
                score = -m_alphaBeta<isPv>(newBoard, -beta, -alpha, newDepth, plyFromRoot + 1, false, newTotalExtensions);
            }
        }

        m_evaluator.popMoveFromAccumulator();

        // The score is invalid if the search was stopped, avoid polluting heuristics
        if(m_shouldStop())
        {
            return 0;
        }

        if(score > alpha)
        {
            alpha = score;
            bestMove = *move;
            if constexpr(isPv)
            {
                m_pvTable.updatePv(*move, plyFromRoot);
            }
        }

        if(score > bestScore)
        {
            bestScore = score;
        }

        // Beta-Cutoff
        if(alpha >= beta)
        {
            // Update move history and killers for quiet moves
            if(board.isQuiet(*move))
            {
                m_heuristics.killerManager.add(*move, plyFromRoot);
                m_heuristics.counterManager.setCounter(*move, prevMove, board.getTurn());
                m_heuristics.quietHistory.update(*move, &performedMoves[MaxMoveCount - quietMovesPerformed], quietMovesPerformed, depth, board.getTurn());
                m_heuristics.continuationHistory.update(m_searchStacks.moves, plyFromRoot, *move, &performedMoves[MaxMoveCount - quietMovesPerformed], quietMovesPerformed, board.getTurn(), depth);
            }

            // Update capture history if the move was a capture
            if(board.isCapture(*move))
            {
                m_heuristics.captureHistory.update(board, *move, &performedMoves[0], captureMovesPerformed, depth);
            }
            break;
        }

        moveNumber++;

        if(board.isQuiet(*move))
        {
            // Count and track quiet moves for LMP and History
            // Quiets are added from the back
            quietMovesPerformed++;
            performedMoves[MaxMoveCount - quietMovesPerformed] = *move;
        }

        // Note: Capture and Quiet are not inverse as promotions can be non-capture but is not quiet
        if(board.isCapture(*move))
        {
            // Count and track capture moves for CaptureHistory
            // Captures are added from the front
            performedMoves[captureMovesPerformed++] = *move;
        }
    }

    // Stop the thread from writing to the TT when search is stopped
    if(m_shouldStop())
    {
        return 0;
    }

    bestScore = std::min(bestScore, maxScore);

    if(skipMove.isNull())
    {
        TTFlag flag = isPv ? TTFlag::EXACT : TTFlag::UPPER_BOUND;
        if(bestScore <= originalAlpha) flag = TTFlag::UPPER_BOUND;
        else if(bestScore >= beta)     flag = TTFlag::LOWER_BOUND;

        m_tt.add(bestScore, bestMove, isPv, depth, plyFromRoot, rawEval, flag, board.getHash());

        if (!board.isChecked()
        && !Evaluator::isMateScore(bestScore)
        && (bestMove.isNull() || !board.isCapture(bestMove))
        && ((flag == TTFlag::EXACT) || (flag == (bestScore >= staticEval ? TTFlag::LOWER_BOUND : TTFlag::UPPER_BOUND)))) {
            m_heuristics.correctionHistory.update(board, bestScore, staticEval, depth);
        }
    }

    return bestScore;
}

inline bool Searcher::m_isDraw(const Board& board, uint32_t plyFromRoot) const
{
    // Check for repeated positions in the current search
    // * Only check for boards backwards until captures occur (halfMoves)
    // * Only check every other board, as the turn has to be correct
    const uint16_t limit = std::min(uint16_t(plyFromRoot), board.getHalfMoves());
    for(uint16_t i = 2; i <= limit; i += 2)
    {
        if(m_searchStacks.hashes[plyFromRoot - i] == board.getHash())
            return true;
    }

    // Check for repeated positions from previous searches
    auto globalSearchIt = m_gameHistory.find(board.getHash());
    if((globalSearchIt != m_gameHistory.end()) && (globalSearchIt->second >= 2))
    {
        return true;
    }

    // Check for 50 move rule
    if(board.getHalfMoves() >= 100)
    {
        return true;
    }

    // Check material draw
    return board.isMaterialDraw();
}

Move Searcher::search(Board board, SearchParameters parameters, SearchResult* searchResult)
{
    eval_t searchScore = 0;
    Move searchBestMove = NULL_MOVE;
    uint8_t searchBestMoveIndex = 0;

    m_tbHits = 0;
    m_stopSearch = false;
    m_numNodesSearched = 0;
    m_parameters = parameters;

    // Clamp the search depth to valid values
    if(!m_parameters.useDepth)
    {
        m_parameters.depth = MaxSearchDepth - 1;
    }
    m_parameters.depth = std::clamp(m_parameters.depth, 1u, MaxSearchDepth - 1);

    m_tt.incrementGeneration();
    m_timer.start();

    // Find all legal moves
    // This is needed even if the moves are provided, as it also initializes
    // parts of the internal board state which such as pinners and blocker, which SEE and moveordering relies on.
    Move* moves = board.getLegalMoves();
    uint8_t numMoves = board.getNumLegalMoves();

    // If search moves are provided, override the generated moves.
    if(m_parameters.numSearchMoves > 0)
    {
        moves = m_parameters.searchMoves;
        numMoves = m_parameters.numSearchMoves;
    }

    // Probe the Syzygy tablebase.
    // If it fails, it will not affect the moves list
    Syzygy::WDLResult tbResult = Syzygy::TBProbeDTZ(board, moves, numMoves);

    m_evaluator.initAccumulatorStack(board);
    eval_t rawEval = m_evaluator.evaluate(board, 0);
    eval_t staticEval = m_adjustEval(rawEval, board);

    // Initialize the search stack by pushing the initial board
    m_searchStacks.hashes[0]      = board.getHash();
    m_searchStacks.staticEvals[0] = staticEval;
    m_searchStacks.moves[0]       = NULL_MOVE;

    uint64_t moveNodeCount[MaxMoveCount] = {0};

    for(uint32_t depth = 1; depth <= m_parameters.depth; depth++)
    {
        m_rootDepth = depth;
        Move bestMove = NULL_MOVE;
        uint8_t bestMoveIndex = 0;
        eval_t alpha = -Evaluator::MateScore;
        eval_t beta = Evaluator::MateScore;
        eval_t alphaDelta = 35;
        eval_t betaDelta = 35;
        eval_t windowAlpha = searchScore - alphaDelta;
        eval_t windowBeta  = searchScore + betaDelta;

        bool rerun = true;
        while(rerun && !m_shouldStop())
        {
            rerun = false;
            m_seldepth = 0;
            bestMove = NULL_MOVE;

            // The local variable for the best move from the previous iteration is used by the move selector.
            // This is in case the move from the transposition is not 'correct' due to a miss.
            // Misses can happen if the position cannot replace another position
            // This is required to allow using results of incomplete searches
            MoveSelector moveSelector = MoveSelector(moves, numMoves, 0, &m_heuristics, &board, searchBestMove, m_searchStacks.moves);

            // Aspiration window
            // Stop using aspiration if the search score or window size is too high
            bool useAlphaWindow = depth > 5 && std::abs(searchScore) < 900 && alphaDelta < 600;
            bool useBetaWindow = depth > 5 && std::abs(searchScore) < 900 && betaDelta < 600;
            alpha = useAlphaWindow ? windowAlpha : -Evaluator::MateScore;
            beta  = useBetaWindow ? windowBeta  : Evaluator::MateScore;

            m_heuristics.killerManager.clearPly(1);

            for (int i = 0; i < numMoves; i++)
            {
                const Move *move = moveSelector.getNextMove();
                uint8_t moveIndex = (move - moves);
                Board newBoard = Board(board);
                newBoard.performMove(*move);
                m_tt.prefetch(newBoard.getHash());
                m_evaluator.pushMoveToAccumulator(board, *move);
                m_searchStacks.moves[0] = *move;

                uint64_t nodesBefore = m_numNodesSearched;
                eval_t score;
                if(i == 0)
                {
                    score = -m_alphaBeta<true>(newBoard, -beta, -alpha, depth - 1, 1, false, 0);
                }
                else
                {
                    score = -m_alphaBeta<false>(newBoard, -alpha - 1, -alpha, depth - 1, 1, true, 0);

                    if(score > alpha)
                    {
                        score = -m_alphaBeta<true>(newBoard, -beta, -alpha, depth - 1, 1, false, 0);
                    }
                }

                moveNodeCount[moveIndex] += m_numNodesSearched - nodesBefore;
                m_evaluator.popMoveFromAccumulator();

                if(m_shouldStop())
                {
                    break;
                }

                // Check if the score was outside the aspiration window
                // It is important to break before the best move is assigned,
                // to avoid returning a move which is outside the window when search is stopped
                if(useBetaWindow && (score >= beta))
                {
                    rerun = true;
                    betaDelta += betaDelta;
                    windowBeta  = std::min<int32_t>(int32_t(searchScore) + int32_t(betaDelta), Evaluator::MateScore);
                    bestMove = NULL_MOVE;
                    bestMoveIndex = 0;
                    m_stats.aspirationBetaFails++;
                    break;
                }

                if(score > alpha)
                {
                    m_pvTable.updatePv(*move, 0);
                    alpha = score;
                    bestMove = *move;
                    bestMoveIndex = moveIndex;
                }
            }

            // Note: !m_shouldStop() is only needed to keep the stats accurate
            if(useAlphaWindow && (alpha <= windowAlpha) && !rerun && !m_shouldStop())
            {
                rerun = true;
                alphaDelta += alphaDelta;
                windowAlpha = std::max<int32_t>(int32_t(searchScore) - int32_t(alphaDelta), -Evaluator::MateScore);
                m_stats.aspirationAlphaFails++;
            }
        }

        // The move found can be used even if search is canceled, if we search the previously best move first
        // If a better move is found, it is guaranteed to be better than the best move at the previous depth
        // If the search is so short that the first iteration does not finish, this will still assign a searchBestMove.
        // As long as bestMove is not a null move.
        if(!bestMove.isNull())
        {
            searchScore = alpha;
            searchBestMove = bestMove;
            searchBestMoveIndex = bestMoveIndex;
        }

        // Send UCI info
        // Note: The last reported depth might not be complete if the search was stopped
        m_sendUciInfo(board, searchScore, depth, tbResult);

        // Exit search if stopped, and avoid storing incomplete search results in the transposition table
        if(m_shouldStop())
        {
            break;
        }

        // Store the result in the transposition table
        m_tt.add(searchScore, searchBestMove, true, depth, 0, rawEval, TTFlag::EXACT, board.getHash());

        // Check if the soft time limit has been reached
        if(m_parameters.useSoftTime)
        {
            // Adjust soft limit based on the fraction of nodes visited for the best root move
            // If the fraction of nodes is high, it is likely that there are not any close contenders
            int64_t bestMoveNodeScale = 1000;
            if(m_numNodesSearched != 0)
            {
                bestMoveNodeScale = int64_t(timeParam1) - int64_t(timeParam2) * moveNodeCount[searchBestMoveIndex] / m_numNodesSearched;
            }

            int64_t adjustedSoftTime = m_parameters.softTime * bestMoveNodeScale / 1000;
            if(m_timer.getMs() >= adjustedSoftTime)
            {
                m_stopSearch = true;
                break;
            }
        }
    }

    m_stats.nodes += m_numNodesSearched;
    m_stats.tbHits += m_tbHits;

    if(m_verbose)
    {
        Interface::UCI::sendBestMove(searchBestMove);
        m_tt.logStats();
        logStats();
    }

    // Report potential search results
    if(searchResult != nullptr)
    {
        searchResult->eval = searchScore;
    }

    return searchBestMove;
}

void Searcher::stop()
{
    m_stopSearch = true;
}

bool Searcher::m_shouldStop()
{
    // Force the first depth iteration to complete
    if(m_rootDepth <= 1)
    {
        return false;
    }

    // Limit the number of calls to getMs which is slow
    if((m_numNodesSearched & 0xff) == 0)
    {
        // Check for timeout
        if(m_parameters.useTime && m_timer.getMs() >= m_parameters.msTime)
        {
            m_stopSearch = true;
        }
    }

    if(m_parameters.useNodes && m_numNodesSearched >= m_parameters.nodes)
    {
        m_stopSearch = true;
    }

    return m_stopSearch;
}

void Searcher::m_sendUciInfo(const Board& board, eval_t score, uint32_t depth, Syzygy::WDLResult tbResult)
{
    if(!m_verbose)
    {
        return;
    }

    // Send UCI info
    Interface::SearchInfo info = Interface::SearchInfo();
    info.depth = depth;
    info.seldepth = m_seldepth;
    info.msTime = m_timer.getMs();
    info.nsTime = m_timer.getNs();
    info.nodes = m_numNodesSearched;
    info.score = score;
    info.hashfull = m_tt.permills();
    info.pvTable = &m_pvTable;
    info.tbHits = m_tbHits;
    info.board = board;
    if(Evaluator::isRealMateScore(score))
    {
        info.mate = true;
        info.mateDistance = Evaluator::getMateDistance(score);
    }
    else
    {
        // Check for table base result
        switch (tbResult)
        {
        case Syzygy::WDLResult::DRAW: info.score = 0; break;
        case Syzygy::WDLResult::LOSS: info.score = -Evaluator::TbMateScore + Evaluator::TbMaxMateDistance; break;
        case Syzygy::WDLResult::WIN:  info.score =  Evaluator::TbMateScore - Evaluator::TbMaxMateDistance; break;
        case Syzygy::WDLResult::FAILED: break;
        }
    }

    Interface::UCI::sendInfo(info);
}

SearchStats Searcher::getStats()
{
    return m_stats;
}

void Searcher::logStats()
{
    std::stringstream ss;
    ss << "\n----------------------------------";
    ss << "\nSearcher Stats:";
    ss << "\n----------------------------------";
    ss << "\nNodes                      " << m_stats.nodes;
    ss << "\nEvaluated Positions:       " << m_stats.evaluations;
    ss << "\nPV-Nodes:                  " << m_stats.pvNodes;
    ss << "\nNon-PV-Nodes:              " << m_stats.nonPvNodes;
    ss << "\nQsearch-Nodes              " << m_stats.qSearchNodes;
    ss << "\nExact TT Values used:      " << m_stats.exactTTValuesUsed;
    ss << "\nLower TT Values used:      " << m_stats.lowerTTValuesUsed;
    ss << "\nUpper TT Values used:      " << m_stats.upperTTValuesUsed;
    ss << "\nTB Hits:                   " << m_stats.tbHits;
    ss << "\nNull-window Searches:      " << m_stats.nullWindowSearches;
    ss << "\nNull-window Re-searches:   " << m_stats.researchesRequired;
    ss << "\nNull-Move Cutoffs:         " << m_stats.nullMoveCutoffs;
    ss << "\nFailed Null-Move Cutoffs:  " << m_stats.failedNullMoveCutoffs;
    ss << "\nFutilityPrunedMoves:       " << m_stats.futilityPrunedMoves;
    ss << "\nRazor Cutoffs:             " << m_stats.razorCutoffs;
    ss << "\nFailed Razor Cutoffs:      " << m_stats.failedRazorCutoffs;
    ss << "\nReverseFutilityCutoffs:    " << m_stats.reverseFutilityCutoffs;
    ss << "\nLate Pruned Moves:         " << m_stats.lmpPrunedMoves;
    ss << "\nHistory Pruned Moves:      " << m_stats.historyPrunedMoves;
    ss << "\nSingular Extensions:       " << m_stats.singularExtensions;
    ss << "\nDouble Extensions:         " << m_stats.doubleExtensions;
    ss << "\nSingular Reductions:       " << m_stats.singularReductions;
    ss << "\nDouble Reductions:         " << m_stats.doubleReductions;
    ss << "\nSingular Extensions Tests: " << m_stats.singularExtensionAttempts;
    ss << "\nSingular Extensions Cuts:  " << m_stats.singularExtensionCuts;
    ss << "\nProbCuts:                  " << m_stats.probCuts;
    ss << "\nProbCut Quiet Searches:    " << m_stats.probCutQSearches;
    ss << "\nProbCut Searches:          " << m_stats.probCutSearches;
    ss << "\nFailed ProbCuts:           " << m_stats.failedProbCuts;
    ss << "\nQuiet SEE Cuts:            " << m_stats.quietSeeCuts;
    ss << "\nSEE Pruned Moves:          " << m_stats.seePrunedMoves;
    ss << "\nAspiration Alpha Fails:    " << m_stats.aspirationAlphaFails;
    ss << "\nAspiration Beta Fails:     " << m_stats.aspirationBetaFails;
    ss << "\n";
    ss << "\nPercentages:";
    ss << "\n----------------------------------";
    ss << "\nRe-Searches:              " << (float) (100 * m_stats.researchesRequired) / m_stats.nullWindowSearches << "%";
    ss << "\nNull-Move Cutoffs:        " << (float) (100 * m_stats.nullMoveCutoffs) / (m_stats.nullMoveCutoffs + m_stats.failedNullMoveCutoffs) << "%";
    ss << "\nRazor Cutoffs:            " << (float) (100 * m_stats.razorCutoffs) / (m_stats.razorCutoffs + m_stats.failedRazorCutoffs) << "%";
    ss << "\nSingular Extension        " << (float) (100 * m_stats.singularExtensions) / (m_stats.singularExtensionAttempts) << "%";
    ss << "\nProbCuts                  " << (float) (100 * m_stats.probCuts) / (m_stats.probCutQSearches) << "%";
    ss << "\nPassing ProbCut QSearches " << (float) (100 * m_stats.probCutSearches) / m_stats.probCutQSearches << "%";
    ss << "\nPassing ProbCut Searches  " << (float) (100 * m_stats.probCuts) / m_stats.probCutSearches << "%";
    ss << "\n----------------------------------";

    DEBUG(ss.str())
}

std::unordered_map<hash_t, uint8_t, HashFunction>& Searcher::getHistory()
{
    return m_gameHistory;
}

void Searcher::addBoardToHistory(const Board& board)
{
    hash_t hash = board.getHash();
    auto it = m_gameHistory.find(hash);
    if(it == m_gameHistory.end())
        m_gameHistory.emplace(hash, 1);
    else
        it->second += 1;
}

void Searcher::clearHistory()
{
    m_gameHistory.clear();
}