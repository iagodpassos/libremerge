// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Mac App Store edition's tips (TipJar.cpp): StoreKit 2, which only
// Swift reaches, behind C functions for the C++ side. The callbacks run on
// any thread (TipJar.cpp takes them to Qt's), their texts valid during the
// call only.

import AppKit
import StoreKit

/// The tips found: a JSON array of {"id", "price"}, or the error.
public typealias LMTipsLoaded = @convention(c) (
	UnsafeMutableRawPointer?, UnsafePointer<CChar>?, UnsafePointer<CChar>?) -> Void
/// A purchase's end: 0 paid, 1 cancelled, 2 waiting for approval, 3 failed,
/// 4 paid but not verified by the App Store, 5 no such tip; and a message.
public typealias LMTipBought = @convention(c) (
	UnsafeMutableRawPointer?, Int32, UnsafePointer<CChar>?) -> Void
/// A tip the App Store finished outside a purchase: its product id.
public typealias LMTipFinished = @convention(c) (UnsafePointer<CChar>?) -> Void

/// The tips found, by product id, for their purchase.
private actor KnownProducts {
	private var byId: [String: Product] = [:]

	func keep(_ products: [Product]) {
		for product in products {
			byId[product.id] = product
		}
	}

	func product(_ id: String) -> Product? {
		return byId[id]
	}
}

private let knownProducts = KnownProducts()

@_cdecl("lm_tips_can_pay")
public func lmTipsCanPay() -> Bool {
	return AppStore.canMakePayments
}

/// Ask the App Store for the tips of ids, product ids one per line.
@_cdecl("lm_tips_load")
public func lmTipsLoad(_ ids: UnsafePointer<CChar>, _ context: UnsafeMutableRawPointer?,
	_ done: LMTipsLoaded)
{
	let wanted = String(cString: ids).split(separator: "\n").map(String.init)
	let contextBits = UInt(bitPattern: context)
	// off the main thread: Qt's event loop, offscreen, runs no main queue
	Task.detached {
		let context = UnsafeMutableRawPointer(bitPattern: contextBits)
		do {
			let products = try await Product.products(for: wanted)
			await knownProducts.keep(products)
			var found: [[String: String]] = []
			for product in products {
				found.append(["id": product.id, "price": product.displayPrice])
			}
			let json = try JSONSerialization.data(withJSONObject: found)
			String(decoding: json, as: UTF8.self).withCString { done(context, $0, nil) }
		} catch {
			error.localizedDescription.withCString { done(context, nil, $0) }
		}
	}
}

/// Buy the tip of id, the App Store's sheet on the window of view (an
/// NSView, the QWidget's winId) when macOS takes one: on the main thread,
/// as the App Store's sheet is.
@_cdecl("lm_tips_purchase")
public func lmTipsPurchase(_ id: UnsafePointer<CChar>, _ view: UnsafeMutableRawPointer?,
	_ context: UnsafeMutableRawPointer?, _ done: LMTipBought)
{
	let productId = String(cString: id)
	let viewBits = UInt(bitPattern: view)
	let contextBits = UInt(bitPattern: context)
	Task { @MainActor in
		let context = UnsafeMutableRawPointer(bitPattern: contextBits)
		func answer(_ status: Int32, _ message: String = "") {
			message.withCString { done(context, status, $0) }
		}
		do {
			var product = await knownProducts.product(productId)
			if product == nil {
				let found = try await Product.products(for: [productId])
				await knownProducts.keep(found)
				product = found.first
			}
			guard let product else {
				answer(5)
				return
			}
			var window: NSWindow?
			if let pointer = UnsafeMutableRawPointer(bitPattern: viewBits) {
				window = Unmanaged<NSView>.fromOpaque(pointer).takeUnretainedValue().window
			}
			let result: Product.PurchaseResult
			if #available(macOS 15.2, *), let window {
				result = try await product.purchase(confirmIn: window)
			} else {
				result = try await product.purchase()
			}
			switch result {
			case .success(.verified(let transaction)):
				await transaction.finish()
				answer(0)
			case .success(.unverified(let transaction, let error)):
				// a tip gives nothing to withhold: finished all the same,
				// so that the App Store stops offering it again
				await transaction.finish()
				answer(4, error.localizedDescription)
			case .userCancelled:
				answer(1)
			case .pending:
				answer(2)
			@unknown default:
				answer(3)
			}
		} catch StoreKitError.userCancelled {
			answer(1)
		} catch {
			answer(3, error.localizedDescription)
		}
	}
}

/// Finish the tips the App Store hands over outside a purchase: one bought
/// while LibreMerge was not running to its end, one approved by Ask to Buy.
/// Called once (TipJar.cpp).
@_cdecl("lm_tips_listen")
public func lmTipsListen(_ finished: LMTipFinished) {
	Task.detached {
		for await update in Transaction.updates {
			switch update {
			case .verified(let transaction):
				await transaction.finish()
				transaction.productID.withCString { finished($0) }
			case .unverified(let transaction, _):
				await transaction.finish()
			}
		}
	}
}
