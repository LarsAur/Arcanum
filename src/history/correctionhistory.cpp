#include <history/correctionhistory.hpp>
#include <uci/option.hpp>
#include <algorithm>

using namespace Arcanum;

CorrectionHistory::CorrectionHistory()
{
    m_pawnCorrections = new int16_t[PawnTableSize];
    m_materialCorrections = new int16_t[MaterialTableSize];
    m_nonPawnCorrections[Color::WHITE] = new int16_t[NonPawnTableSize];
    m_nonPawnCorrections[Color::BLACK] = new int16_t[NonPawnTableSize];

    ASSERT_OR_EXIT(m_pawnCorrections != nullptr, "Failed to allocate memory for CorrectionHistory pawn table")
    ASSERT_OR_EXIT(m_materialCorrections != nullptr, "Failed to allocate memory for CorrectionHistory material table")
    ASSERT_OR_EXIT(m_nonPawnCorrections[Color::WHITE] != nullptr, "Failed to allocate memory for CorrectionHistory non-pawn table")
    ASSERT_OR_EXIT(m_nonPawnCorrections[Color::BLACK] != nullptr, "Failed to allocate memory for CorrectionHistory non-pawn table")

    clear();
}

CorrectionHistory::~CorrectionHistory()
{
    delete[] m_pawnCorrections;
    delete[] m_materialCorrections;
    delete[] m_nonPawnCorrections[Color::WHITE];
    delete[] m_nonPawnCorrections[Color::BLACK];
}

uint32_t CorrectionHistory::m_getPawnIndex(hash_t pawnHash, Color turn) const
{
    constexpr hash_t HashMask = ((PawnTableSize / 2) - 1) << 1;
    return static_cast<uint32_t>((pawnHash & HashMask) + turn);
}

uint32_t CorrectionHistory::m_getMaterialIndex(hash_t materialHash, Color turn) const
{
    constexpr hash_t HashMask = ((MaterialTableSize / 2) - 1) << 1;
    return static_cast<uint32_t>((materialHash & HashMask) + turn);
}

uint32_t CorrectionHistory::m_getNonPawnIndex(hash_t nonPawnHash, Color turn) const
{
    constexpr hash_t HashMask = ((NonPawnTableSize / 2) - 1) << 1;
    return static_cast<uint32_t>((nonPawnHash & HashMask) + turn);
}

void CorrectionHistory::update(const Board& board, eval_t bestScore, eval_t staticEval, uint8_t depth)
{
    int32_t correction = (bestScore - staticEval);
    eval_t bonus = std::clamp(correction * depth * 4, -BonusLimit, BonusLimit);
    Color turn = board.getTurn();

    // Pawn correction
    uint32_t pawnIndex = m_getPawnIndex(board.getPawnHash(), turn);
    m_pawnCorrections[pawnIndex] += bonus - m_pawnCorrections[pawnIndex] * abs(bonus) / CorrectionLimit;

    // Material correction
    uint32_t materialIndex = m_getMaterialIndex(board.getMaterialHash(), turn);
    m_materialCorrections[materialIndex] += bonus - m_materialCorrections[materialIndex] * abs(bonus) / CorrectionLimit;

    // Non-pawn correction
    uint32_t whiteNonPawnIndex = m_getNonPawnIndex(board.getNonPawnHash(Color::WHITE), turn);
    m_nonPawnCorrections[Color::WHITE][whiteNonPawnIndex] += bonus - m_nonPawnCorrections[Color::WHITE][whiteNonPawnIndex] * abs(bonus) / CorrectionLimit;

    uint32_t blackNonPawnIndex = m_getNonPawnIndex(board.getNonPawnHash(Color::BLACK), turn);
    m_nonPawnCorrections[Color::BLACK][blackNonPawnIndex] += bonus - m_nonPawnCorrections[Color::BLACK][blackNonPawnIndex] * abs(bonus) / CorrectionLimit;
}

eval_t CorrectionHistory::get(const Board& board) const
{
    int32_t correction;
    Color turn = board.getTurn();

    // Pawn correction
    uint32_t pawnIndex = m_getPawnIndex(board.getPawnHash(), turn);
    correction = static_cast<int32_t>(m_pawnCorrections[pawnIndex]);

    // Material correction
    uint32_t materialIndex = m_getMaterialIndex(board.getMaterialHash(), turn);
    correction += static_cast<int32_t>(m_materialCorrections[materialIndex]);

    // Non-pawn correction
    uint32_t whiteNonPawnIndex = m_getNonPawnIndex(board.getNonPawnHash(Color::WHITE), turn);
    correction += static_cast<int32_t>(m_nonPawnCorrections[Color::WHITE][whiteNonPawnIndex]);

    uint32_t blackNonPawnIndex = m_getNonPawnIndex(board.getNonPawnHash(Color::BLACK), turn);
    correction += static_cast<int32_t>(m_nonPawnCorrections[Color::BLACK][blackNonPawnIndex]);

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

    for(size_t i = 0; i < NonPawnTableSize; i++)
    {
        m_nonPawnCorrections[Color::WHITE][i] = 0;
        m_nonPawnCorrections[Color::BLACK][i] = 0;
    }
}