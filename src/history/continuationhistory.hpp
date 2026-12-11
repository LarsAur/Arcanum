#pragma once

#include <types.hpp>
#include <move.hpp>

namespace Arcanum
{
    class ContinuationHistory
    {
        private:
            static constexpr uint32_t TableSize = 2*6*64*2*6*64;
            // [prevColor][prevPiece][prevTo][color][movePiece][moveTo]
            int32_t* m_scores;
            uint32_t m_getIndex(Color prevColor, Piece prevPiece, square_t prevTo, Color color, Piece movePiece, square_t moveTo);
            void m_addBonus(Color prevColor, const Move& prevMove, Color color, const Move& move, int32_t bonus);
            int32_t m_getScore(Color prevColor, const Move& prevMove, Color color, const Move& move);
            int32_t m_getBonus(uint8_t depth);
        public:
            ContinuationHistory();
            ~ContinuationHistory();
            void update(const Move* moveStack, uint8_t plyFromRoot, const Move& move, const Move* quiets, uint8_t numQuiets, Color turn, uint8_t depth);
            int32_t get(const Move* moveStack, uint8_t plyFromRoot, const Move& move, Color turn);
            void clear();
    };
}