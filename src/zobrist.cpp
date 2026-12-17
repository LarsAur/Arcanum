#include <zobrist.hpp>
#include <board.hpp>
#include <utils.hpp>
#include <fen.hpp>
#include <random>

using namespace Arcanum;

hash_t Zobrist::m_tables[6][2][64];
hash_t Zobrist::m_enPassantTable[65]; // Only 16 is actually used, index 64 is used to not read out of bounds
hash_t Zobrist::m_castleRights[16];
hash_t Zobrist::m_blackToMove;

void Zobrist::init()
{
    std::mt19937 generator(0);
    std::uniform_int_distribution<uint64_t> distribution(0, UINT64_MAX);

    for(int i = 0; i < 6; i++)
    {
        for(int j = 0; j < 2; j++)
        {
            for(int k = 0; k < 64; k++)
            {
                m_tables[i][j][k] = distribution(generator);
            }
        }
    }

    for(int i = 0; i < 64; i++)
    {
        m_enPassantTable[i] = distribution(generator);
    }
    m_enPassantTable[Square::NONE] = 0LL;

    for(int i = 1; i < 16; i++)
    {
        m_castleRights[i] = distribution(generator);
    }
    m_castleRights[0] = 0LL;

    m_blackToMove = distribution(generator);
}

inline void Zobrist::m_addAllPieces(hash_t &hash, hash_t &materialHash, bitboard_t bitboard, uint8_t pieceType, Color pieceColor)
{
    int i = 0;
    while (bitboard)
    {
        int pieceIdx = popLS1B(&bitboard);
        materialHash ^= m_tables[pieceType][pieceColor][i];
        hash ^= m_tables[pieceType][pieceColor][pieceIdx];
        i++;
    }
}

void Zobrist::initializeHashes(Board &board)
{
    board.m_hash = 0LL;
    board.m_pawnHash = 0LL;
    board.m_materialHash = 0LL;
    board.m_nonPawnHash[Color::WHITE] = 0LL;
    board.m_nonPawnHash[Color::BLACK] = 0LL;

    // Pawns
    m_addAllPieces(board.m_pawnHash, board.m_materialHash, board.m_bbTypedPieces[Piece::PAWN][Color::WHITE], Piece::PAWN, Color::WHITE);
    m_addAllPieces(board.m_pawnHash, board.m_materialHash, board.m_bbTypedPieces[Piece::PAWN][Color::BLACK], Piece::PAWN, Color::BLACK);
    // Rooks
    m_addAllPieces(board.m_nonPawnHash[Color::WHITE], board.m_materialHash, board.m_bbTypedPieces[Piece::ROOK][Color::WHITE], Piece::ROOK, Color::WHITE);
    m_addAllPieces(board.m_nonPawnHash[Color::BLACK], board.m_materialHash, board.m_bbTypedPieces[Piece::ROOK][Color::BLACK], Piece::ROOK, Color::BLACK);
    // Knights
    m_addAllPieces(board.m_nonPawnHash[Color::WHITE], board.m_materialHash, board.m_bbTypedPieces[Piece::KNIGHT][Color::WHITE], Piece::KNIGHT, Color::WHITE);
    m_addAllPieces(board.m_nonPawnHash[Color::BLACK], board.m_materialHash, board.m_bbTypedPieces[Piece::KNIGHT][Color::BLACK], Piece::KNIGHT, Color::BLACK);
    // Bishops
    m_addAllPieces(board.m_nonPawnHash[Color::WHITE], board.m_materialHash, board.m_bbTypedPieces[Piece::BISHOP][Color::WHITE], Piece::BISHOP, Color::WHITE);
    m_addAllPieces(board.m_nonPawnHash[Color::BLACK], board.m_materialHash, board.m_bbTypedPieces[Piece::BISHOP][Color::BLACK], Piece::BISHOP, Color::BLACK);
    // Queens
    m_addAllPieces(board.m_nonPawnHash[Color::WHITE], board.m_materialHash, board.m_bbTypedPieces[Piece::QUEEN][Color::WHITE], Piece::QUEEN, Color::WHITE);
    m_addAllPieces(board.m_nonPawnHash[Color::BLACK], board.m_materialHash, board.m_bbTypedPieces[Piece::QUEEN][Color::BLACK], Piece::QUEEN, Color::BLACK);
    // Kings
    m_addAllPieces(board.m_nonPawnHash[Color::WHITE], board.m_materialHash, board.m_bbTypedPieces[Piece::KING][Color::WHITE], Piece::KING, Color::WHITE);
    m_addAllPieces(board.m_nonPawnHash[Color::BLACK], board.m_materialHash, board.m_bbTypedPieces[Piece::KING][Color::BLACK], Piece::KING, Color::BLACK);

    if(board.m_turn == BLACK)
    {
        board.m_hash ^= m_blackToMove;
    }

    board.m_pawnHash ^= m_enPassantTable[board.m_enPassantSquare];
    board.m_hash     ^= board.m_nonPawnHash[Color::WHITE];
    board.m_hash     ^= board.m_nonPawnHash[Color::BLACK];
    board.m_hash     ^= board.m_pawnHash;
    board.m_hash     ^= m_castleRights[board.m_castleRights];
}

void Zobrist::updateHashes(Board &board, Move move, square_t oldEnPassantSquare, square_t newEnPassantSquare, uint8_t oldCastleRights, uint8_t newCastleRights)
{
    // XOR in and out the moved piece corresponding to its location
    if(move.isPromotion())
    {
        Piece promoteType = move.promotedPiece();
        uint8_t pawnCount = CNTSBITS(board.m_bbTypedPieces[Piece::PAWN][board.m_turn]);
        uint8_t promoteCount = CNTSBITS(board.m_bbTypedPieces[promoteType][board.m_turn]) - 1;
        board.m_hash ^= m_tables[Piece::PAWN][board.m_turn][move.from] ^ m_tables[promoteType][board.m_turn][move.to];
        board.m_pawnHash ^= m_tables[Piece::PAWN][board.m_turn][move.from];
        board.m_nonPawnHash[board.m_turn] ^= m_tables[promoteType][board.m_turn][move.to];
        board.m_materialHash ^= m_tables[promoteType][board.m_turn][promoteCount] ^ m_tables[Piece::PAWN][board.m_turn][pawnCount];
    }
    else
    {
        uint8_t pieceIndex = move.movedPiece();
        hash_t moveHash = m_tables[pieceIndex][board.m_turn][move.from] ^ m_tables[pieceIndex][board.m_turn][move.to];
        board.m_hash ^= moveHash;
        board.m_pawnHash ^= moveHash * (move.moveInfo & MoveInfoBit::PAWN_MOVE); // Multiplication works as MoveInfoBit::PAWN_MOVE == 1
        board.m_nonPawnHash[board.m_turn] ^= moveHash * !(move.moveInfo & MoveInfoBit::PAWN_MOVE);
    }

    // Handle the moved rook when castling
    if(move.isCastle())
    {
        const CastleIndex castleIndex = move.castleIndex();
        const square_t rookFrom = Move::CastleRookFrom[castleIndex];
        const square_t rookTo = Move::CastleRookTo[castleIndex];
        hash_t rookHash = m_tables[Piece::ROOK][board.m_turn][rookTo] ^ m_tables[Piece::ROOK][board.m_turn][rookFrom];
        board.m_nonPawnHash[board.m_turn] ^= rookHash;
        board.m_hash ^= rookHash;
    }

    // XOR out the captured piece
    if(move.isCapture())
    {
        Color opponent = Color(board.m_turn^1);

        if(move.moveInfo & MoveInfoBit::ENPASSANT)
        {
            Arcanum::square_t oldEnPassantTarget = oldEnPassantSquare > 32 ? oldEnPassantSquare - 8 : oldEnPassantSquare + 8;
            uint8_t count = CNTSBITS(board.m_bbTypedPieces[Piece::PAWN][opponent]);
            board.m_hash ^= m_tables[Piece::PAWN][opponent][oldEnPassantTarget];
            board.m_pawnHash ^= m_tables[Piece::PAWN][opponent][oldEnPassantTarget];
            board.m_materialHash ^= m_tables[Piece::PAWN][opponent][count];
        }
        else if(move.moveInfo & MoveInfoBit::CAPTURE_PAWN)
        {
            uint8_t count = CNTSBITS(board.m_bbTypedPieces[Piece::PAWN][opponent]);
            board.m_hash ^= m_tables[Piece::PAWN][opponent][move.to];
            board.m_pawnHash ^= m_tables[Piece::PAWN][opponent][move.to];
            board.m_materialHash ^= m_tables[Piece::PAWN][opponent][count];
        }
        else
        {
            uint8_t capturedIndex = move.capturedPiece();
            uint8_t count = CNTSBITS(board.m_bbTypedPieces[capturedIndex][opponent]);
            board.m_hash ^= m_tables[capturedIndex][opponent][move.to];
            board.m_materialHash ^= m_tables[capturedIndex][opponent][count];
            board.m_nonPawnHash[opponent] ^= m_tables[capturedIndex][opponent][move.to];
        }
    }

    hash_t enPassantHash = m_enPassantTable[oldEnPassantSquare] ^ m_enPassantTable[newEnPassantSquare];
    board.m_pawnHash ^= enPassantHash;
    board.m_hash ^= enPassantHash;
    board.m_hash ^= m_blackToMove;
    board.m_hash ^= m_castleRights[oldCastleRights] ^ m_castleRights[newCastleRights];

    #ifdef VERIFY_HASH
    // Verify hash
    Board b(board);
    b.m_turn = Color(b.m_turn^1);
    Zobrist::initializeHashes(b);
    if(b.m_hash != board.m_hash
    || b.m_pawnHash != board.m_pawnHash
    || b.m_materialHash != board.m_materialHash
    || b.m_nonPawnHash[Color::WHITE] != board.m_nonPawnHash[Color::WHITE]
    || b.m_nonPawnHash[Color::BLACK] != board.m_nonPawnHash[Color::BLACK])
    {
        DEBUG(FEN::toString(board))
        DEBUG(move << " " << move.moveInfo)
        if(board.m_hash != b.m_hash)
        ERROR("Hash: " << board.m_hash << " != " << b.m_hash << " (Correct)")
        if(board.m_pawnHash != b.m_pawnHash)
        ERROR("Pawn Hash: " << board.m_pawnHash << " != " << b.m_pawnHash << " (Correct)")
        if(board.m_materialHash != b.m_materialHash)
        ERROR("Material Hash: " << board.m_materialHash << " != " << b.m_materialHash << " (Correct)")
        if(board.m_nonPawnHash[Color::WHITE] != b.m_nonPawnHash[Color::WHITE])
        ERROR("Non-Pawn Hash White: " << board.m_nonPawnHash[Color::WHITE] << " != " << b.m_nonPawnHash[Color::WHITE] << " (Correct)")
        if(board.m_nonPawnHash[Color::BLACK] != b.m_nonPawnHash[Color::BLACK])
        ERROR("Non-Pawn Hash Black: " << board.m_nonPawnHash[Color::BLACK] << " != " << b.m_nonPawnHash[Color::BLACK] << " (Correct)")
        exit(EXIT_FAILURE);
    }
    #endif
}

void Zobrist::updateHashesAfterNullMove(Board& board, square_t oldEnPassantSquare)
{
    hash_t enPassantHash = m_enPassantTable[oldEnPassantSquare];
    board.m_pawnHash ^= enPassantHash;
    board.m_hash ^= enPassantHash;
    board.m_hash ^= m_blackToMove;
}