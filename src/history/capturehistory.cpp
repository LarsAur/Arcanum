#include <history/capturehistory.hpp>

using namespace Arcanum;

CaptureHistory::CaptureHistory()
{
    m_historyScore = new int16_t[TableSize];
    ASSERT_OR_EXIT(m_historyScore != nullptr, "Failed to allocate memory for capture history table")
    clear();
}

CaptureHistory::~CaptureHistory()
{
    delete[] m_historyScore;
}

inline uint32_t CaptureHistory::m_getIndex(Color turn, square_t to, Piece movedPiece, Piece capturedPiece)
{
    return capturedPiece + 6 * (movedPiece + 6 * (to + 64 * turn));
}

inline int16_t CaptureHistory::m_getBonus(uint8_t depth)
{
    return std::min(2000, 16 * depth * depth);
}

void CaptureHistory::m_addBonus(const Board& board, const Move& move, int16_t bonus)
{
    Piece capturedPiece = board.getCapturedPiece(move);
    Color turn = board.getTurn();
    uint32_t index = m_getIndex(turn, move.to, move.movedPiece(), capturedPiece);
    m_historyScore[index] += bonus - (m_historyScore[index] * std::abs(bonus) / 16384);
}

void CaptureHistory::update(const Board& board, const Move& bestMove, const Move* captures, uint8_t numCaptures, uint8_t depth)
{
    int16_t bonus = m_getBonus(depth);

    m_addBonus(board, bestMove, bonus);

    for(uint8_t i = 0; i < numCaptures; i++)
    {
        m_addBonus(board, captures[i], -bonus);
    }
}

int32_t CaptureHistory::get(const Board& board, const Move& move)
{
    Piece capturedPiece = board.getCapturedPiece(move);
    Color turn = board.getTurn();
    return m_historyScore[m_getIndex(turn, move.to, move.movedPiece(), capturedPiece)];
}

void CaptureHistory::clear()
{
    memset(m_historyScore, 0, TableSize*sizeof(int16_t));
}