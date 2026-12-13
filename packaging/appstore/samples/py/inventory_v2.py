"""Inventory service: stock levels, reorder rules and costs."""

import argparse
import json
import logging
from dataclasses import dataclass
from pathlib import Path

LOG = logging.getLogger(__name__)
REORDER_THRESHOLD = 15
DEFAULT_SUPPLIER = "Acme Supplies"


@dataclass
class Item:
    sku: str
    name: str
    quantity: int
    unit_price: float
    supplier: str = DEFAULT_SUPPLIER


def load_items(path: Path) -> list[Item]:
    data = json.loads(path.read_text(encoding="utf-8"))
    return [Item(**entry) for entry in data["items"]]


def needs_reorder(item: Item) -> bool:
    return item.quantity < REORDER_THRESHOLD


def stock_value(items: list[Item]) -> float:
    return sum(item.quantity * item.unit_price for item in items)


def reorder_list(items: list[Item]) -> list[str]:
    return [item.sku for item in items if needs_reorder(item)]


def reorder_cost(items: list[Item]) -> float:
    missing = (REORDER_THRESHOLD - item.quantity for item in items
               if needs_reorder(item))
    return sum(missing) * 1.0


def report(path: Path) -> None:
    items = load_items(path)
    LOG.info("Loaded %d items", len(items))
    print(f"Stock value: {stock_value(items):.2f}")
    print(f"Reorder: {', '.join(reorder_list(items))}")
    print(f"Reorder cost: {reorder_cost(items):.2f}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("file", type=Path, nargs="?", default=Path("inventory.json"))
    report(parser.parse_args().file)
