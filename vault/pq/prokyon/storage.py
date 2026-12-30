"""Ciphertext-only coding. The reader must authenticate the catalogue first."""

from dataclasses import dataclass

import zfec

from .providers import MAX, RS, Refused, array, digest, fixed, integer, require


@dataclass(frozen=True)
class Fragment:
    index: int
    data: bytes


class Ninefold:
    identifier = RS

    @staticmethod
    def split(data):
        size = integer(len(data), 16, MAX + 16)
        width = (size + 4) // 5
        padded = data.ljust(width * 5, b"\x00")
        parts = zfec.Encoder(5, 9).encode(
            [padded[i * width : (i + 1) * width] for i in range(5)]
        )
        return tuple(Fragment(i, part) for i, part in enumerate(parts))

    @staticmethod
    def join(shards, size):
        integer(size, 16, MAX + 16)
        require(len(shards) == 5 and len({s.index for s in shards}) == 5)
        chunks = zfec.Decoder(5, 9).decode(
            [fixed(s.data, (size + 4) // 5) for s in shards],
            [integer(s.index, 0, 8) for s in shards],
        )
        padded = b"".join(chunks)
        require(not any(padded[size:]))
        return padded[:size]

    @staticmethod
    def catalogue(content_id, parts):
        return [[s.index, digest(b"part", content_id, s.index, s.data)] for s in parts]

    @staticmethod
    def select(content_id, catalogue, size, pieces):
        for i, row in enumerate(array(catalogue, 9)):
            index, value = array(row, 2)
            require(integer(index) == i)
            fixed(value, 48)
        valid = {}
        require(len(pieces) <= 32)
        for part in pieces:
            if not isinstance(part, Fragment):
                continue
            i = part.index
            if type(i) is not int or i not in range(9) or i in valid:
                continue
            if type(part.data) is not bytes or len(part.data) != (size + 4) // 5:
                continue
            if digest(b"part", content_id, i, part.data) == catalogue[i][1]:
                valid[i] = part
                if len(valid) == 5:
                    return list(valid.values())
        raise Refused("insufficient authenticated fragments")
