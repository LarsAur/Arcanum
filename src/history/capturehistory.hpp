#pragma once

#include <types.hpp>
#include <move.hpp>
#include <board.hpp>

namespace Arcanum
{
    class CaptureHistory
    {
        private:
            static constexpr uint32_t TableSize = 2 * 64 * 6 * 6;
            //  [MovedColor][MovedTo][MovedPiece][CapturedPiece]
            int16_t* m_historyScore;
            uint32_t m_getIndex(Color turn, square_t to, Piece movedPiece, Piece capturedPiece);
            int16_t m_getBonus(uint8_t depth);
            void m_addBonus(const Board& board, const Move& move, int16_t bonus);
        public:
            CaptureHistory();
            ~CaptureHistory();
            void update(const Board& board, const Move& bestMove, const Move* captures, uint8_t numCaptures, uint8_t depth);
            int32_t get(const Board& board, const Move& move);
            void clear();
    };
}