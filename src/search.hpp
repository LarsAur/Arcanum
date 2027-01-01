#pragma once

#include <types.hpp>
#include <board.hpp>
#include <eval.hpp>
#include <transpositiontable.hpp>
#include <moveordering.hpp>
#include <pvtable.hpp>
#include <timer.hpp>
#include <syzygy.hpp>
#include <vector>
#include <unordered_map>
#include <memory>
#include <atomic>

namespace Arcanum
{
    constexpr uint32_t MaxSearchDepth = 64;// Maximum search depth in root
    constexpr uint32_t MaxSearchPly = 96;  // Maximum number of half-moves ply from root

    class HashFunction
    {
        public:
        size_t operator()(const hash_t& hash) const {
            return hash;
        }
    };

    struct SearchStacks
    {
        hash_t hashes      [MaxSearchPly];
        eval_t staticEvals [MaxSearchPly];
        Move   moves       [MaxSearchPly];
    };

    // https://www.wbec-ridderkerk.nl/html/UCIProtocol.html

    typedef struct SearchStats
    {
        uint64_t nodes;       // Number of nodes visited
        uint64_t evaluations; // Number of calls to board.evaulate()
        uint64_t pvNodes;
        uint64_t nonPvNodes;
        uint64_t qSearchNodes;
        uint64_t exactTTValuesUsed;
        uint64_t lowerTTValuesUsed;
        uint64_t upperTTValuesUsed;
        uint64_t tbHits;
        uint64_t researchesRequired;
        uint64_t nullWindowSearches;
        uint64_t nullMoveCutoffs;
        uint64_t failedNullMoveCutoffs;
        uint64_t futilityPrunedMoves;
        uint64_t razorCutoffs;
        uint64_t failedRazorCutoffs;
        uint64_t reverseFutilityCutoffs;
        uint64_t lmpPrunedMoves;
        uint64_t historyPrunedMoves;
        uint64_t singularExtensions;
        uint64_t doubleExtensions;
        uint64_t singularReductions;
        uint64_t doubleReductions;
        uint64_t singularExtensionAttempts;
        uint32_t singularExtensionCuts;
        uint64_t probCuts;
        uint64_t probCutQSearches;
        uint64_t probCutSearches;
        uint64_t failedProbCuts;
        uint64_t aspirationAlphaFails;
        uint64_t aspirationBetaFails;
        uint64_t quietSeeCuts;
        uint64_t seePrunedMoves;

        SearchStats() :
            nodes(0),
            evaluations(0),
            pvNodes(0),
            nonPvNodes(0),
            qSearchNodes(0),
            exactTTValuesUsed(0),
            lowerTTValuesUsed(0),
            upperTTValuesUsed(0),
            tbHits(0),
            researchesRequired(0),
            nullWindowSearches(0),
            nullMoveCutoffs(0),
            failedNullMoveCutoffs(0),
            futilityPrunedMoves(0),
            razorCutoffs(0),
            failedRazorCutoffs(0),
            reverseFutilityCutoffs(0),
            lmpPrunedMoves(0),
            historyPrunedMoves(0),
            singularExtensions(0),
            doubleExtensions(0),
            singularReductions(0),
            doubleReductions(0),
            singularExtensionAttempts(0),
            singularExtensionCuts(0),
            probCuts(0),
            probCutQSearches(0),
            probCutSearches(0),
            failedProbCuts(0),
            aspirationAlphaFails(0),
            aspirationBetaFails(0),
            quietSeeCuts(0),
            seePrunedMoves(0)
        {};

    } SearchStats;

    struct SearchParameters
    {
        bool useTime;
        bool useSoftTime;
        bool useNodes;
        bool useDepth;
        bool useSoftTimeLimit;

        int64_t msTime;
        int64_t softTime;
        uint64_t nodes;
        uint32_t depth;
        uint32_t mate; // TODO: This requires a search with only exact pruning
        bool infinite;
        uint32_t numSearchMoves;
        Move searchMoves[MaxMoveCount];

        SearchParameters() :
            useTime(false),
            useSoftTime(false),
            useNodes(false),
            useDepth(false),
            useSoftTimeLimit(false),
            msTime(0),
            softTime(0),
            nodes(0),
            depth(0),
            mate(0),
            infinite(false),
            numSearchMoves(0)
        {};
    };

    struct SearchResult
    {
        eval_t eval;
    };

    class Searcher
    {
        private:
            std::unordered_map<hash_t, uint8_t, HashFunction> m_gameHistory;
            TranspositionTable m_tt;
            SearchStacks m_searchStacks;
            uint8_t* m_lmrReductions;
            uint32_t m_lmpThresholds[2][MaxSearchDepth];
            eval_t m_staticPruneMargins[2][MaxSearchDepth];
            Timer m_timer;
            Evaluator m_evaluator;
            MoveOrderHeuristics m_heuristics;
            PvTable m_pvTable;
            SearchParameters m_parameters;
            SearchStats m_stats;
            uint64_t m_tbHits;
            uint64_t m_numNodesSearched; // Number of nodes searched in a search call. Used to terminate search based on number of nodes.
            uint8_t m_seldepth;
            uint32_t m_rootDepth;
            bool m_verbose; // Print use output and stats while searching
            std::atomic<bool> m_stopSearch;

            eval_t m_adjustEval(eval_t rawEval, Board& board);
            bool m_isDraw(const Board& board, uint32_t plyFromRoot) const;
            bool m_shouldStop();
            void m_sendUciInfo(const Board& board, eval_t score, uint32_t depth, Syzygy::WDLResult tbResult);
            void m_initializeTables();
            uint8_t m_getReduction(uint8_t depth, uint8_t moveNumber) const;

            template <bool isPv>
            eval_t m_alphaBeta(Board& board, eval_t alpha, eval_t beta, int depth, uint32_t plyFromRoot, bool cutnode, int32_t totalExtensions, Move skipMove = NULL_MOVE);
            template <bool isPv>
            eval_t m_alphaBetaQuiet(Board& board, eval_t alpha, eval_t beta, uint32_t plyFromRoot);
        public:
            Searcher(bool verbose = true);
            ~Searcher();
            Move search(Board board, SearchParameters parameters, SearchResult* searchResult = nullptr);
            void stop();
            void resizeTT(uint32_t mbSize);
            void clear();
            void setVerbose(bool enable);
            SearchStats getStats();
            void logStats();
            std::unordered_map<hash_t, uint8_t, HashFunction>& getHistory();
            void addBoardToHistory(const Board& board);
            void clearHistory();
    };
}