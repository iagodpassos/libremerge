"""Inventory service: stock levels and reorder rules."""

import json
import logging
from dataclasses import dataclass

LOG = logging.getLogger(__name__)
REORDER_THRESHOLD = 10
DEFAULT_SUPPLIER = "Acme Supplies"


@dataclass
class Item:
    sku: str
    name: str
    quantity: int
    unit_price: float


def load_items(path):
    with open(path) as source:
        data = json.load(source)
    return [Item(**entry) for entry in data["items"]]


def needs_reorder(item):
    return item.quantity < REORDER_THRESHOLD


def stock_value(items):
    total = 0
    for item in items:
        total += item.quantity * item.unit_price
    return total


def reorder_list(items):
    result = []
    for item in items:
        if needs_reorder(item):
            result.append(item.sku)
    return result


def report(path):
    items = load_items(path)
    LOG.info("Loaded %d items", len(items))
    print("Stock value:", stock_value(items))
    print("Reorder:", ", ".join(reorder_list(items)))


if __name__ == "__main__":
    report("inventory.json")
