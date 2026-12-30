#include <history/continuationhistory.hpp>

using namespace Arcanum;

ContinuationHistory::ContinuationHistory()
{
    m_scores = new int16_t[TableSize];
    ASSERT_OR_EXIT(m_scores != nullptr, "Failed to allocate memory for continuation history table")
    clear();
}

ContinuationHistory::~ContinuationHistory()
{
    delete[] m_scores;
}

inline uint32_t ContinuationHistory::m_getIndex(Color prevColor, Piece prevPiece, square_t prevTo, Color color, Piece movePiece, square_t moveTo)
{
    return moveTo + 64 * (movePiece + 6 * (color + 2 * (prevTo + 64 * (prevPiece + 6 * prevColor))));
}

void ContinuationHistory::m_addBonus(Color prevColor, const Move& prevMove, Color color, const Move& move, int16_t bonus)
{
    // Filter prev null moves as they do not have a moved piece or destination square
    if(prevMove.isNull()) return;

    uint32_t index = m_getIndex(prevColor, prevMove.movedPiece(), prevMove.to, color, move.movedPiece(), move.to);
    m_scores[index] += bonus - (m_scores[index] * std::abs(bonus) / 16384);
}

int16_t ContinuationHistory::m_getScore(Color prevColor, const Move& prevMove, Color color, const Move& move)
{
    // Filter prev null moves as they do not have a moved piece or destination square
    if(prevMove.isNull()) return 0;

    uint32_t index = m_getIndex(prevColor, prevMove.movedPiece(), prevMove.to, color, move.movedPiece(), move.to);
    return m_scores[index];
}

int16_t ContinuationHistory::m_getBonus(uint8_t depth)
{
    return std::min(2000, 16 * depth * depth);
}

void ContinuationHistory::update(const Move* moveStack, uint8_t plyFromRoot, const Move& move, const Move* quiets, uint8_t numQuiets, Color turn, uint8_t depth)
{
    int16_t bonus = m_getBonus(depth);

    for(uint8_t i = 0; i < numQuiets; i++)
    {
        switch(plyFromRoot)
        {
            default: m_addBonus(turn, moveStack[plyFromRoot - 4], turn, quiets[i], -bonus);
                [[fallthrough]];
            case 3:
                [[fallthrough]];
            case 2: m_addBonus(turn, moveStack[plyFromRoot - 2], turn, quiets[i], -bonus);
                [[fallthrough]];
            case 1: m_addBonus(Color(turn^1), moveStack[plyFromRoot - 1], turn, quiets[i], -bonus);
                [[fallthrough]];
            case 0: break;
        }
    }

    switch(plyFromRoot)
    {
        default: m_addBonus(turn, moveStack[plyFromRoot - 4], turn, move, bonus);
            [[fallthrough]];
        case 3:
            [[fallthrough]];
        case 2: m_addBonus(turn, moveStack[plyFromRoot - 2], turn, move, bonus);
            [[fallthrough]];
        case 1: m_addBonus(Color(turn^1), moveStack[plyFromRoot - 1], turn, move, bonus);
            [[fallthrough]];
        case 0: break;
    }
}

int32_t ContinuationHistory::get(const Move* moveStack, uint8_t plyFromRoot, const Move& move, Color turn)
{
    int32_t score = 0;

    switch(plyFromRoot)
    {
        default: score += m_getScore(turn, moveStack[plyFromRoot - 4], turn, move);
            [[fallthrough]];
        case 3:
            [[fallthrough]];
        case 2: score += m_getScore(turn, moveStack[plyFromRoot - 2], turn, move);
            [[fallthrough]];
        case 1: score += m_getScore(Color(turn^1), moveStack[plyFromRoot - 1], turn, move);
            [[fallthrough]];
        case 0: break;
    }

    return score;
}

void ContinuationHistory::clear()
{
    memset(m_scores, 0, TableSize*sizeof(int16_t));
}