#include <history/correctionhistory.hpp>
#include <algorithm>

using namespace Arcanum;

CorrectionHistory::CorrectionHistory()
{
    m_pawnCorrections = new int16_t[PawnTableSize];
    m_materialCorrections = new int16_t[MaterialTableSize];

    ASSERT_OR_EXIT(m_pawnCorrections != nullptr, "Failed to allocate memory for CorrectionHistory pawn table")
    ASSERT_OR_EXIT(m_materialCorrections != nullptr, "Failed to allocate memory for CorrectionHistory material table")

    clear();
}

CorrectionHistory::~CorrectionHistory()
{
    delete[] m_pawnCorrections;
    delete[] m_materialCorrections;
}

uint32_t CorrectionHistory::m_getPawnIndex(hash_t pawnHash, Color turn) const
{
    constexpr hash_t HashMask = ((PawnTableSize / 2) - 1) << 1;
    return static_cast<uint32_t>((pawnHash & HashMask) + turn);
}

uint32_t CorrectionHistory::m_getMaterialIndex(hash_t materialHash, Color turn) const
{
    constexpr hash_t HashMask = (MaterialTableSize / 2) - 1;
    return static_cast<uint32_t>((materialHash & HashMask) + turn);
}

void CorrectionHistory::update(const Board& board, eval_t bestScore, eval_t staticEval, uint8_t depth)
{
    int32_t correction = (bestScore - staticEval);
    eval_t bonus = std::clamp(correction * depth * 4, -BonusLimit, BonusLimit);

    // Pawn correction
    uint32_t pawnIndex = m_getPawnIndex(board.getPawnHash(), board.getTurn());
    m_pawnCorrections[pawnIndex] += bonus - m_pawnCorrections[pawnIndex] * abs(bonus) / CorrectionLimit;

    // Material correction
    uint32_t materialIndex = m_getMaterialIndex(board.getMaterialHash(), board.getTurn());
    m_materialCorrections[materialIndex] += bonus - m_materialCorrections[materialIndex] * abs(bonus) / CorrectionLimit;
}

eval_t CorrectionHistory::get(const Board& board) const
{
    int32_t correction = 0;
    // Pawn correction
    uint32_t pawnIndex = m_getPawnIndex(board.getPawnHash(), board.getTurn());
    correction += static_cast<int32_t>(m_pawnCorrections[pawnIndex]);

    // Material correction
    uint32_t materialIndex = m_getMaterialIndex(board.getMaterialHash(), board.getTurn());
    correction += static_cast<int32_t>(m_materialCorrections[materialIndex]);

    return static_cast<eval_t>(correction / 256);
}

void CorrectionHistory::clear()
{
    for(size_t i = 0; i < PawnTableSize; i++)
    {
        m_pawnCorrections[i] = 0;
    }

    for(size_t i = 0; i < MaterialTableSize; i++)
    {
        m_materialCorrections[i] = 0;
    }
}